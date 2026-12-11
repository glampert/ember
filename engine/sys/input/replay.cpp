// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: replay.cpp
// Brief: Input recording and playback (replay.hpp): the `.einp` encoder and decoder, the recorder,
//        the player, synthetic input and the game hook.
// ================================================================================================

#include "ember/engine/sys/input/replay.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/compression/compression.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/sys/appender.hpp"
#include "ember/engine/sys/cmdline.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/sys/fs/async_reader.hpp"

namespace ember::sys::input
{
namespace
{

// The largest recording a player loads: a day of busy play is far below it.
constexpr u64 kMaxFileBytes = 16u * 1024u * 1024u;
constexpr u32 kDefaultRecordKib = 256;

EMBER_FORCEINLINE void put_u16(u8* out, u16 value)
{
    out[0] = static_cast<u8>(value);
    out[1] = static_cast<u8>(value >> 8);
}

EMBER_FORCEINLINE void put_u32(u8* out, u32 value)
{
    for (u32 i = 0; i < 4; ++i)
    {
        out[i] = static_cast<u8>(value >> (i * 8));
    }
}

EMBER_FORCEINLINE void put_u64(u8* out, u64 value)
{
    put_u32(out, static_cast<u32>(value));
    put_u32(out + 4, static_cast<u32>(value >> 32));
}

EMBER_FORCEINLINE u16 get_u16(const u8* in)
{
    return static_cast<u16>(in[0] | (in[1] << 8));
}

EMBER_FORCEINLINE u32 get_u32(const u8* in)
{
    return static_cast<u32>(in[0]) | (static_cast<u32>(in[1]) << 8) | (static_cast<u32>(in[2]) << 16) |
           (static_cast<u32>(in[3]) << 24);
}

EMBER_FORCEINLINE u64 get_u64(const u8* in)
{
    return static_cast<u64>(get_u32(in)) | (static_cast<u64>(get_u32(in + 4)) << 32);
}

EMBER_FORCEINLINE u8 pad_flags(const PadSnapshot& pad)
{
    return static_cast<u8>((pad.connected ? 1u : 0u) | (pad.analog ? 2u : 0u) | (pad.rumble ? 4u : 0u));
}

// The f32 fields compare and travel as bit patterns: a replay is exact or it is nothing.
EMBER_FORCEINLINE u32 bits_of(f32 value)
{
    return bit_cast<u32>(value);
}

} // namespace

// ------------------------------------------------------------------------------------------------
// The format

namespace einp
{

void write_header(const Header& header, u8 (&out)[kHeaderBytes])
{
    for (u8& byte : out)
    {
        byte = 0;
    }

    put_u32(out, kMagic);
    put_u16(out + 4, header.version);
    put_u16(out + 6, header.flags);
    out[8] = static_cast<u8>(header.platform);
    out[9] = header.tick_rate;
    put_u32(out + 12, header.frame_count);
    put_u32(out + 16, header.payload_bytes);
    put_u32(out + 20, header.payload_crc);
}

const char* read_header(std::span<const u8> file, Header& out)
{
    if (file.size() < kHeaderBytes)
    {
        return "shorter than its header";
    }
    if (get_u32(file.data()) != kMagic)
    {
        return "not an input recording (no EINP magic)";
    }

    out.version = get_u16(file.data() + 4);
    if (out.version != kVersion)
    {
        return "a format version this build cannot read";
    }

    out.flags = get_u16(file.data() + 6);
    out.platform = static_cast<Platform>(file[8]);
    out.tick_rate = file[9];
    out.frame_count = get_u32(file.data() + 12);
    out.payload_bytes = get_u32(file.data() + 16);
    out.payload_crc = get_u32(file.data() + 20);

    if (out.platform != Platform::Ps2 && out.platform != Platform::Pc)
    {
        return "an unknown platform";
    }
    if (out.payload_bytes != file.size() - kHeaderBytes)
    {
        return "a payload size that disagrees with the file (truncated?)";
    }
    if (compression::crc32(0, file.subspan(kHeaderBytes)) != out.payload_crc)
    {
        return "a payload CRC that does not match (damaged)";
    }
    return nullptr;
}

u32 encode_frame(const InputFrame& previous, const InputFrame& frame, std::span<u8> out)
{
    EMBER_ASSERT(out.size() >= kMaxFrameBytes);

    u8* const bytes = out.data();
    u32 at = 1;
    u8 change = 0;

    for (u32 port = 0; port < kPadPorts; ++port)
    {
        const PadSnapshot& was = previous.pads[port];
        const PadSnapshot& now = frame.pads[port];
        EMBER_ASSERT(now.held <= 0xFFFFu);

        const u32 sticks_now[4] = { bits_of(now.left_x), bits_of(now.left_y), bits_of(now.right_x),
                                    bits_of(now.right_y) };
        const u32 sticks_was[4] = { bits_of(was.left_x), bits_of(was.left_y), bits_of(was.right_x),
                                    bits_of(was.right_y) };

        u32 field_bits = 0;
        field_bits |= pad_flags(now) != pad_flags(was) ? kFieldFlags : 0u;
        field_bits |= now.held != was.held ? kFieldHeld : 0u;
        for (u32 axis = 0; axis < 4; ++axis)
        {
            field_bits |= sticks_now[axis] != sticks_was[axis] ? static_cast<u32>(kFieldLeftX) << axis : 0u;
        }
        const u8 fields = static_cast<u8>(field_bits);

        if (fields == 0)
        {
            continue;
        }

        change |= static_cast<u8>(kChangePad0 << port);
        bytes[at++] = fields;
        if ((fields & kFieldFlags) != 0)
        {
            bytes[at++] = pad_flags(now);
        }
        if ((fields & kFieldHeld) != 0)
        {
            put_u16(bytes + at, static_cast<u16>(now.held));
            at += 2;
        }
        for (u32 axis = 0; axis < 4; ++axis)
        {
            if ((fields & (kFieldLeftX << axis)) != 0)
            {
                put_u32(bytes + at, sticks_now[axis]);
                at += 4;
            }
        }
    }

    if (frame.key_count > 0)
    {
        EMBER_ASSERT(frame.key_count <= kMaxKeyEvents);
        change |= kChangeKeys;
        bytes[at++] = static_cast<u8>(frame.key_count);
        for (u32 i = 0; i < frame.key_count; ++i)
        {
            bytes[at++] = key_usage(frame.keys[i].key);
            bytes[at++] = frame.keys[i].down ? 1 : 0;
        }
    }

    if (frame.state_hash != 0)
    {
        change |= kChangeHash;
        put_u64(bytes + at, frame.state_hash);
        at += 8;
    }

    bytes[0] = change;
    return at;
}

bool decode_frame(std::span<const u8> payload, u32& offset, const InputFrame& previous, InputFrame& out)
{
    const auto take = [&](u32 bytes) -> const u8*
    {
        if (offset > payload.size() || payload.size() - offset < bytes)
        {
            return nullptr;
        }
        const u8* const at = payload.data() + offset;
        offset += bytes;
        return at;
    };

    const u8* const change_byte = take(1);
    if (change_byte == nullptr)
    {
        return false;
    }

    const u8 change = *change_byte;
    if ((change & ~(kChangePad0 | kChangePad1 | kChangeKeys | kChangeHash)) != 0)
    {
        return false;
    }

    for (u32 port = 0; port < kPadPorts; ++port)
    {
        PadSnapshot pad = previous.pads[port];
        if ((change & (kChangePad0 << port)) != 0)
        {
            const u8* const fields_byte = take(1);
            if (fields_byte == nullptr || (*fields_byte & ~0x3Fu) != 0 || *fields_byte == 0)
            {
                return false;
            }

            const u8 fields = *fields_byte;
            if ((fields & kFieldFlags) != 0)
            {
                const u8* const flags = take(1);
                if (flags == nullptr || (*flags & ~7u) != 0)
                {
                    return false;
                }
                pad.connected = (*flags & 1u) != 0;
                pad.analog = (*flags & 2u) != 0;
                pad.rumble = (*flags & 4u) != 0;
            }
            if ((fields & kFieldHeld) != 0)
            {
                const u8* const held = take(2);
                if (held == nullptr)
                {
                    return false;
                }
                pad.held = get_u16(held);
            }

            f32* const sticks[4] = { &pad.left_x, &pad.left_y, &pad.right_x, &pad.right_y };
            for (u32 axis = 0; axis < 4; ++axis)
            {
                if ((fields & (kFieldLeftX << axis)) != 0)
                {
                    const u8* const value = take(4);
                    if (value == nullptr)
                    {
                        return false;
                    }
                    *sticks[axis] = bit_cast<f32>(get_u32(value));
                }
            }
        }
        out.pads[port] = pad;
    }

    out.key_count = 0;
    if ((change & kChangeKeys) != 0)
    {
        const u8* const count = take(1);
        if (count == nullptr || *count == 0 || *count > kMaxKeyEvents)
        {
            return false;
        }

        const u8* const pairs = take(static_cast<u32>(*count) * 2u);
        if (pairs == nullptr)
        {
            return false;
        }
        for (u32 i = 0; i < *count; ++i)
        {
            if (pairs[i * 2 + 1] > 1)
            {
                return false;
            }
            out.keys[i] = KeyEvent{ static_cast<Key>(pairs[i * 2]), pairs[i * 2 + 1] != 0 };
        }
        out.key_count = *count;
    }

    out.state_hash = 0;
    if ((change & kChangeHash) != 0)
    {
        const u8* const hash = take(8);
        if (hash == nullptr)
        {
            return false;
        }
        out.state_hash = get_u64(hash);
    }
    return true;
}

} // namespace einp

// ------------------------------------------------------------------------------------------------
// Recorder

bool InputRecorder::begin(u32 capacity_bytes, u16 flags)
{
    reset();
    if (capacity_bytes < einp::kMaxFrameBytes || !m_buffer.init(capacity_bytes, mem::Tag::Input))
    {
        return false;
    }

    m_header = einp::Header{};
    m_header.flags = flags;
    return true;
}

void InputRecorder::reset()
{
    m_buffer.shutdown();
    m_header = einp::Header{};
    m_previous = InputFrame{};
    m_full = false;
}

bool InputRecorder::record(const InputFrame& frame)
{
    if (!active() || m_full)
    {
        return false;
    }

    if (m_buffer.capacity() - m_buffer.size() < einp::kMaxFrameBytes)
    {
        m_full = true;
        log::warning(log::Channel::Input, "input recording: the %u KiB buffer is full after %u frames; it stops here",
                     m_buffer.capacity() / 1024, m_header.frame_count);
        return false;
    }

    u8 encoded[einp::kMaxFrameBytes];
    const u32 bytes = einp::encode_frame(m_previous, frame, encoded);
    m_buffer.append(std::span<const u8>{ encoded, bytes });

    if (frame.state_hash != 0)
    {
        m_header.flags = static_cast<u16>(m_header.flags | einp::kFlagHashes);
    }
    m_previous = frame;
    ++m_header.frame_count;
    return true;
}

void InputRecorder::finished_header(u8 (&out)[einp::kHeaderBytes]) const
{
    einp::Header header = m_header;
    header.payload_bytes = m_buffer.size();
    header.payload_crc = compression::crc32(0, std::span<const u8>{ m_buffer.data(), m_buffer.size() });
    einp::write_header(header, out);
}

u32 InputRecorder::file_bytes(std::span<u8> out) const
{
    const u32 total = einp::kHeaderBytes + m_buffer.size();
    if (out.size() < total)
    {
        return 0;
    }

    u8 head[einp::kHeaderBytes];
    finished_header(head);
    for (u32 i = 0; i < einp::kHeaderBytes; ++i)
    {
        out[i] = head[i];
    }
    for (u32 i = 0; i < m_buffer.size(); ++i)
    {
        out[einp::kHeaderBytes + i] = m_buffer[i];
    }
    return total;
}

bool InputRecorder::write(const char* path) const
{
    if (!active())
    {
        return false;
    }

    u8 head[einp::kHeaderBytes];
    finished_header(head);

    fs::WriteFile file;
    if (!file.open(path, fs::WriteMode::Truncate)) [[unlikely]]
    {
        log::error(log::Channel::Input, "input recording: cannot create %s", path);
        return false;
    }

    const bool written = file.write(head, sizeof(head)) == sizeof(head) &&
                         file.write(m_buffer.data(), m_buffer.size()) == m_buffer.size();
    file.close();
    if (!written) [[unlikely]]
    {
        log::error(log::Channel::Input, "input recording: writing %s failed", path);
    }
    return written;
}

// ------------------------------------------------------------------------------------------------
// Player

bool InputPlayer::open(const char* path)
{
    reset();

    fs::ReadFile file;
    if (!file.open(path)) [[unlikely]]
    {
        log::error(log::Channel::Input, "input playback: cannot open %s", path);
        return false;
    }

    const u64 size = file.size();
    if (size < einp::kHeaderBytes || size > kMaxFileBytes) [[unlikely]]
    {
        log::error(log::Channel::Input, "input playback: %s is %llu bytes, not a recording", path, size);
        return false;
    }

    const u32 bytes = static_cast<u32>(size);
    if (!m_file.init(bytes, mem::Tag::Input)) [[unlikely]]
    {
        log::error(log::Channel::Input, "input playback: no memory for %u bytes", bytes);
        return false;
    }

    m_file.resize(bytes);
    if (file.read(m_file.data(), bytes) != bytes) [[unlikely]]
    {
        log::error(log::Channel::Input, "input playback: reading %s failed", path);
        reset();
        return false;
    }

    const char* const problem = einp::read_header(std::span<const u8>{ m_file.data(), m_file.size() }, m_header);
    if (problem != nullptr) [[unlikely]]
    {
        log::error(log::Channel::Input, "input playback: %s is %s", path, problem);
        reset();
        return false;
    }
    return true;
}

bool InputPlayer::load(std::span<const u8> file)
{
    reset();
    if (file.empty() || !m_file.init(static_cast<u32>(file.size()), mem::Tag::Input))
    {
        return false;
    }

    m_file.append(file);
    if (einp::read_header(std::span<const u8>{ m_file.data(), m_file.size() }, m_header) != nullptr)
    {
        reset();
        return false;
    }
    return true;
}

void InputPlayer::reset()
{
    m_file.shutdown();
    m_header = einp::Header{};
    m_previous = InputFrame{};
    m_offset = 0;
    m_played = 0;
    m_damaged = false;
}

bool InputPlayer::next(InputFrame& frame)
{
    if (!active() || m_damaged || m_played >= m_header.frame_count)
    {
        return false;
    }

    const std::span<const u8> payload{ m_file.data() + einp::kHeaderBytes, m_header.payload_bytes };
    if (!einp::decode_frame(payload, m_offset, m_previous, frame)) [[unlikely]]
    {
        m_damaged = true;
        log::error(log::Channel::Input, "input playback: frame %u is damaged", m_played);
        return false;
    }

    m_previous = frame;
    ++m_played;
    return true;
}

// ------------------------------------------------------------------------------------------------
// Synthetic input

SyntheticInput::SyntheticInput(u32 seed)
    : m_state{ seed != 0 ? seed : 1u }
{
}

u32 SyntheticInput::random()
{
    // xorshift32
    m_state ^= m_state << 13;
    m_state ^= m_state >> 17;
    m_state ^= m_state << 5;
    return m_state;
}

f32 SyntheticInput::random_axis()
{
    // A multiple of 1/1024 in [-1, 1]: exact on every float unit.
    const s32 steps = static_cast<s32>(random() % 2049u) - 1024;
    return static_cast<f32>(steps) * (1.0f / 1024.0f);
}

void SyntheticInput::next(InputFrame& frame)
{
    constexpr f32 kStep = 1.0f / 64.0f;

    if (m_frame % 30 == 0)
    {
        for (f32& target : m_targets)
        {
            target = random_axis();
        }
    }

    for (u32 axis = 0; axis < 4; ++axis)
    {
        const f32 gap = m_targets[axis] - m_sticks[axis];
        if (gap > kStep)
        {
            m_sticks[axis] += kStep;
        }
        else if (gap < -kStep)
        {
            m_sticks[axis] -= kStep;
        }
        else
        {
            m_sticks[axis] = m_targets[axis];
        }
    }

    if (random() % 16u == 0)
    {
        m_held ^= 1u << (random() % kPadButtons);
    }

    frame = InputFrame{};
    PadSnapshot& pad = frame.pads[0];
    pad.connected = true;
    pad.analog = true;
    pad.held = m_held;
    pad.left_x = m_sticks[0];
    pad.left_y = m_sticks[1];
    pad.right_x = m_sticks[2];
    pad.right_y = m_sticks[3];

    if (m_key_frames > 0)
    {
        if (--m_key_frames == 0)
        {
            frame.keys[frame.key_count++] = KeyEvent{ m_key, false };
        }
    }
    else if (random() % 90u == 0)
    {
        m_key = static_cast<Key>(key_usage(Key::A) + random() % 26u);
        m_key_frames = 8;
        frame.keys[frame.key_count++] = KeyEvent{ m_key, true };
    }

    ++m_frame;
}

// ------------------------------------------------------------------------------------------------
// The game hook

InputReplay::InputReplay(Pads* pads, Keyboard* keyboard)
    : m_pads{ pads }
    , m_keyboard{ keyboard }
{
}

bool InputReplay::record_to(const char* path, u32 capacity_bytes)
{
    u16 flags = 0;
    flags = static_cast<u16>(flags | (m_pads != nullptr ? einp::kFlagPads : 0));
    flags = static_cast<u16>(flags | (m_keyboard != nullptr ? einp::kFlagKeyboard : 0));

    if (!m_recorder.begin(capacity_bytes, flags)) [[unlikely]]
    {
        log::error(log::Channel::Input, "input recording: no memory for %u bytes", capacity_bytes);
        return false;
    }

    m_record_path = path;
    log::info(log::Channel::Input, "input recording: to %s (%u KiB)", path, capacity_bytes / 1024);
    return true;
}

bool InputReplay::play_from(const char* path)
{
    if (!m_player.open(path))
    {
        return false;
    }

    const einp::Header& header = m_player.header();
    log::info(log::Channel::Input, "input playback: %s, %u frames recorded on %s%s", path, header.frame_count,
              header.platform == Platform::Ps2 ? "PS2" : "PC",
              (header.flags & einp::kFlagHashes) != 0 ? ", with state hashes" : "");

    if (header.platform != kPlatform && (header.flags & einp::kFlagHashes) != 0)
    {
        log::warning(log::Channel::Input,
                     "input playback: recorded on another platform: its state hashes will not match here");
    }
    return true;
}

void InputReplay::use_synthetic(u32 seed)
{
    m_synthetic = SyntheticInput{ seed };
    m_use_synthetic = true;
    log::info(log::Channel::Input, "input: synthetic, seed %u", seed);
}

bool InputReplay::start()
{
    const char* const play = cmdline::flag_value("--play-input");
    const char* const record = cmdline::flag_value("--record-input");
    if (play != nullptr && record != nullptr) [[unlikely]]
    {
        log::error(log::Channel::Input, "input: --play-input and --record-input are exclusive");
        return false;
    }

    if (cmdline::has_flag("--synthetic-input") && !m_use_synthetic)
    {
        use_synthetic(cmdline::flag_u32("--synthetic-input", 1));
    }
    if (play != nullptr && !m_player.active() && !play_from(play))
    {
        return false;
    }
    if (record != nullptr && !m_recorder.active() &&
        !record_to(record, cmdline::flag_u32("--record-input-kib", kDefaultRecordKib) * 1024u))
    {
        return false;
    }
    return true;
}

void InputReplay::read_devices(InputFrame& frame) const
{
    frame = InputFrame{};
    if (m_pads != nullptr)
    {
        for (u32 port = 0; port < kPadPorts; ++port)
        {
            frame.pads[port] = m_pads->snapshot(static_cast<PadPort>(port));
        }
    }

    if (m_keyboard != nullptr)
    {
        for (const KeyEvent& event : m_keyboard->events())
        {
            frame.keys[frame.key_count++] = event;
        }
    }
}

void InputReplay::apply(const InputFrame& frame)
{
    if (m_pads != nullptr)
    {
        for (u32 port = 0; port < kPadPorts; ++port)
        {
            m_pads->replace_state(static_cast<PadPort>(port), frame.pads[port]);
        }
    }

    if (m_keyboard != nullptr)
    {
        m_keyboard->replace_events(std::span<const KeyEvent>{ frame.keys, frame.key_count });
    }
}

bool InputReplay::begin_frame(u32 /*frame*/)
{
    if (m_player.active())
    {
        if (!m_player.next(m_frame))
        {
            return false;
        }
        apply(m_frame);
        return true;
    }

    if (m_use_synthetic)
    {
        m_synthetic.next(m_frame);
        apply(m_frame);
        return true;
    }

    if (m_pads != nullptr)
    {
        m_pads->update();
    }

    if (m_keyboard != nullptr)
    {
        m_keyboard->update(fs::loaders_busy() || background_writer_busy());
    }

    read_devices(m_frame);
    return true;
}

void InputReplay::end_frame(u32 frame, u64 state_hash)
{
    if (m_player.active() && m_frame.state_hash != 0)
    {
        if (state_hash == m_frame.state_hash)
        {
            ++m_hashes_checked;
        }
        else if (!m_mismatch) [[unlikely]]
        {
            m_mismatch = true;
            m_mismatch_frame = frame;
            log::error(log::Channel::Input, "input replay: FAIL at frame %u (recorded 0x%016llx, now 0x%016llx)", frame,
                       m_frame.state_hash, state_hash);
        }
    }

    if (m_recorder.active())
    {
        m_frame.state_hash = state_hash;
        if (m_recorder.record(m_frame) && state_hash != 0)
        {
            ++m_hashes_recorded;
        }
    }
}

int InputReplay::stop()
{
    int exit_code = 0;

    if (m_recorder.active())
    {
        if (m_recorder.write(m_record_path))
        {
            log::info(log::Channel::Input, "input recording: %u frames, %u hashes, %u bytes in %s",
                      m_recorder.frame_count(), m_hashes_recorded, einp::kHeaderBytes + m_recorder.payload_bytes(),
                      m_record_path);
        }
        else
        {
            exit_code = 1;
        }
        m_recorder.reset();
    }

    if (m_player.active())
    {
        const u32 played = m_player.frames_played();
        const u32 total = m_player.frame_count();
        if (m_player.damaged()) [[unlikely]]
        {
            log::error(log::Channel::Input, "input replay: FAIL, the recording is damaged at frame %u", played);
            exit_code = 1;
        }
        else if (m_mismatch)
        {
            exit_code = 1; // FAIL logged at the frame
        }
        else
        {
            log::info(log::Channel::Input, "input replay: PASS (%u of %u frames, %u hashes matched)", played, total,
                      m_hashes_checked);
        }
        m_player.reset();
    }

    return exit_code;
}

} // namespace ember::sys::input
