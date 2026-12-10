// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: replay_tests.cpp
// Brief: Input recording and playback (engine/sys/input/replay.hpp) on both platforms: the `.einp`
//        encoder and decoder, the header's checks, the recorder and player through memory and
//        through user/, edges and the keyboard's held set rebuilt on playback, the hash check,
//        synthetic input, and no memory until a recording or playback starts.
// ================================================================================================

#include "ember/engine/bits.hpp"
#include "ember/engine/mem/ledger.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/sys/input.hpp"
#include "ember/engine/sys/input/replay.hpp"
#include "ember/engine/sys/save/slot_archive.hpp"
#include "ember/engine/test/test.hpp"

#include <array>

using namespace ember;
using namespace ember::sys::input;

namespace
{

InputFrame busy_frame(u32 seed)
{
    InputFrame frame;
    frame.pads[0].connected = true;
    frame.pads[0].analog = true;
    frame.pads[0].rumble = (seed & 1u) != 0;
    frame.pads[0].held = pad_button_bit(PadButton::Cross) | (seed & 0x00F0u);
    frame.pads[0].left_x = 0.5f;
    frame.pads[0].left_y = -0.25f * static_cast<f32>(seed % 4);
    frame.pads[0].right_x = -1.0f;
    frame.pads[0].right_y = 0.125f;
    frame.pads[1].connected = (seed & 2u) != 0;
    frame.pads[1].held = pad_button_bit(PadButton::Start);
    frame.keys[0] = KeyEvent{ Key::A, true };
    frame.keys[1] = KeyEvent{ Key::Escape, false };
    frame.key_count = 2;
    frame.state_hash = 0x0123456789ABCDEFull + seed;
    return frame;
}

bool same_pad(const PadSnapshot& a, const PadSnapshot& b)
{
    return a.connected == b.connected && a.analog == b.analog && a.rumble == b.rumble && a.held == b.held &&
           bit_cast<u32>(a.left_x) == bit_cast<u32>(b.left_x) && bit_cast<u32>(a.left_y) == bit_cast<u32>(b.left_y) &&
           bit_cast<u32>(a.right_x) == bit_cast<u32>(b.right_x) && bit_cast<u32>(a.right_y) == bit_cast<u32>(b.right_y);
}

bool same_frame(const InputFrame& a, const InputFrame& b)
{
    if (!same_pad(a.pads[0], b.pads[0]) || !same_pad(a.pads[1], b.pads[1]) || a.key_count != b.key_count ||
        a.state_hash != b.state_hash)
    {
        return false;
    }
    for (u32 i = 0; i < a.key_count; ++i)
    {
        if (a.keys[i].key != b.keys[i].key || a.keys[i].down != b.keys[i].down)
        {
            return false;
        }
    }
    return true;
}

// A recording of `count` frames from SyntheticInput, hashes on every other frame, as a file.
u32 make_file(std::span<u8> out, u32 count, u32 seed, InputFrame* frames)
{
    InputRecorder recorder;
    if (!recorder.begin(64 * 1024, einp::kFlagPads | einp::kFlagKeyboard))
    {
        return 0;
    }

    SyntheticInput input{ seed };
    for (u32 i = 0; i < count; ++i)
    {
        InputFrame frame;
        input.next(frame);
        frame.state_hash = i % 2 == 0 ? 0x1000u + i : 0;
        recorder.record(frame);
        if (frames != nullptr)
        {
            frames[i] = frame;
        }
    }
    return recorder.file_bytes(out);
}

} // namespace

EMBER_TEST(InputReplay, FourCharacterCodes)
{
    EMBER_CHECK_EQ(make_4cc('E', 'I', 'N', 'P'), 0x504E4945u);
    EMBER_CHECK_EQ(sys::save::detail::kArchiveMagic, 0x53424D45u); // "EMBS", unchanged by make_4cc
    EMBER_CHECK_EQ(einp::kMagic, make_4cc('E', 'I', 'N', 'P'));
}

EMBER_TEST(InputReplay, FramesRoundTrip)
{
    std::array<u8, einp::kMaxFrameBytes> bytes{};
    const InputFrame zero;

    // Every field, against an empty frame.
    const InputFrame frame = busy_frame(5);
    const u32 size = einp::encode_frame(zero, frame, bytes);
    EMBER_CHECK(size <= einp::kMaxFrameBytes);

    InputFrame decoded;
    u32 offset = 0;
    EMBER_REQUIRE(einp::decode_frame({ bytes.data(), size }, offset, zero, decoded));
    EMBER_CHECK_EQ(offset, size);
    EMBER_CHECK(same_frame(frame, decoded));

    // Against itself, with no keys and no hash: one byte.
    InputFrame idle = frame;
    idle.key_count = 0;
    idle.state_hash = 0;
    EMBER_CHECK_EQ(einp::encode_frame(idle, idle, bytes), 1u);
    EMBER_CHECK_EQ(bytes[0], 0u);

    // One stick moved: change mask, field mask, 4 bytes.
    InputFrame moved = idle;
    moved.pads[0].right_y = 0.25f;
    EMBER_CHECK_EQ(einp::encode_frame(idle, moved, bytes), 6u);
    EMBER_CHECK_EQ(bytes[0], einp::kChangePad0);
    EMBER_CHECK_EQ(bytes[1], einp::kFieldRightY);

    offset = 0;
    EMBER_REQUIRE(einp::decode_frame({ bytes.data(), 6 }, offset, idle, decoded));
    EMBER_CHECK(same_frame(moved, decoded));

    // A hash alone: change mask and 8 bytes.
    InputFrame hashed = idle;
    hashed.state_hash = 7;
    EMBER_CHECK_EQ(einp::encode_frame(idle, hashed, bytes), 9u);
    EMBER_CHECK_EQ(bytes[0], einp::kChangeHash);

    // The worst case fits the bound.
    InputFrame full = busy_frame(3);
    full.pads[1] = full.pads[0];
    full.pads[1].left_x = 0.75f;
    full.key_count = kMaxKeyEvents;
    for (u32 i = 0; i < kMaxKeyEvents; ++i)
    {
        full.keys[i] = KeyEvent{ Key::B, i % 2 == 0 };
    }
    EMBER_CHECK(einp::encode_frame(zero, full, bytes) <= einp::kMaxFrameBytes);
}

EMBER_TEST(InputReplay, DamagedFramesAreRefused)
{
    std::array<u8, einp::kMaxFrameBytes> bytes{};
    const InputFrame zero;
    const u32 size = einp::encode_frame(zero, busy_frame(1), bytes);

    InputFrame out;
    for (u32 cut = 0; cut < size; ++cut)
    {
        u32 offset = 0;
        EMBER_CHECK(!einp::decode_frame({ bytes.data(), cut }, offset, zero, out));
    }

    u32 offset = 0;
    bytes[0] = 0x80; // an unknown change bit
    EMBER_CHECK(!einp::decode_frame({ bytes.data(), size }, offset, zero, out));
}

EMBER_TEST(InputReplay, RecorderAndPlayerInMemory)
{
    std::array<u8, 64 * 1024> file{};
    InputFrame frames[300];
    const u32 bytes = make_file(file, 300, 9, frames);
    EMBER_REQUIRE(bytes > einp::kHeaderBytes);

    einp::Header header;
    EMBER_REQUIRE(einp::read_header({ file.data(), bytes }, header) == nullptr);
    EMBER_CHECK_EQ(header.frame_count, 300u);
    EMBER_CHECK(header.platform == kPlatform);
    EMBER_CHECK((header.flags & einp::kFlagHashes) != 0);

    InputPlayer player;
    EMBER_REQUIRE(player.load({ file.data(), bytes }));
    u32 played = 0;
    InputFrame frame;
    while (player.next(frame))
    {
        EMBER_CHECK(same_frame(frame, frames[played]));
        ++played;
    }
    EMBER_CHECK_EQ(played, 300u);
    EMBER_CHECK(!player.damaged());
}

EMBER_TEST(InputReplay, HeaderChecks)
{
    std::array<u8, 64 * 1024> file{};
    const u32 bytes = make_file(file, 60, 3, nullptr);
    einp::Header header;

    EMBER_CHECK(einp::read_header({ file.data(), 10 }, header) != nullptr);        // short
    EMBER_CHECK(einp::read_header({ file.data(), bytes - 1 }, header) != nullptr); // truncated
    file[einp::kHeaderBytes + 3] ^= 0x40;                                          // damaged payload
    EMBER_CHECK(einp::read_header({ file.data(), bytes }, header) != nullptr);
    file[einp::kHeaderBytes + 3] ^= 0x40;
    EMBER_CHECK(einp::read_header({ file.data(), bytes }, header) == nullptr);

    file[4] = 2; // version
    EMBER_CHECK(einp::read_header({ file.data(), bytes }, header) != nullptr);
    file[4] = 1;
    file[8] = 9; // platform
    EMBER_CHECK(einp::read_header({ file.data(), bytes }, header) != nullptr);
    file[8] = static_cast<u8>(kPlatform);
    file[0] = 'X'; // magic
    EMBER_CHECK(einp::read_header({ file.data(), bytes }, header) != nullptr);
}

EMBER_TEST(InputReplay, FullBufferStops)
{
    InputRecorder recorder;
    EMBER_REQUIRE(recorder.begin(einp::kMaxFrameBytes * 3, einp::kFlagPads));
    u32 recorded = 0;
    for (u32 i = 0; i < 100; ++i)
    {
        recorded += recorder.record(busy_frame(i)) ? 1u : 0u;
    }
    EMBER_CHECK(recorder.full());
    EMBER_CHECK(recorded >= 2 && recorded < 100);
    EMBER_CHECK_EQ(recorder.frame_count(), recorded);
}

EMBER_TEST(InputReplay, DevicesRebuildEdgesAndHeldKeys)
{
    Pads pads; // not initialized: playback needs no driver
    Keyboard keyboard;

    PadSnapshot pad;
    pad.connected = true;
    pad.held = pad_button_bit(PadButton::Cross);
    pads.replace_state(PadPort::Port0, pad);
    EMBER_CHECK(pads.state(PadPort::Port0).was_pressed(PadButton::Cross));

    pads.replace_state(PadPort::Port0, pad);
    EMBER_CHECK(pads.state(PadPort::Port0).is_held(PadButton::Cross));
    EMBER_CHECK(!pads.state(PadPort::Port0).was_pressed(PadButton::Cross));

    pad.held = 0;
    pads.replace_state(PadPort::Port0, pad);
    EMBER_CHECK(pads.state(PadPort::Port0).was_released(PadButton::Cross));
    EMBER_CHECK(same_pad(pads.snapshot(PadPort::Port0), pad));

    const KeyEvent down[] = { { Key::A, true } };
    keyboard.replace_events(down);
    EMBER_CHECK(keyboard.is_held(Key::A));
    EMBER_CHECK(keyboard.was_pressed(Key::A));
    keyboard.replace_events({});
    EMBER_CHECK(keyboard.is_held(Key::A));
    EMBER_CHECK(!keyboard.was_pressed(Key::A));
    const KeyEvent up[] = { { Key::A, false } };
    keyboard.replace_events(up);
    EMBER_CHECK(!keyboard.is_held(Key::A));
}

EMBER_TEST(InputReplay, SyntheticIsDeterministic)
{
    SyntheticInput a{ 42 };
    SyntheticInput b{ 42 };
    SyntheticInput c{ 43 };
    bool differs = false;
    u32 keys = 0;
    for (u32 i = 0; i < 600; ++i)
    {
        InputFrame fa;
        InputFrame fb;
        InputFrame fc;
        a.next(fa);
        b.next(fb);
        c.next(fc);
        EMBER_CHECK(same_frame(fa, fb));
        differs = differs || !same_frame(fa, fc);
        keys += fa.key_count;
        EMBER_CHECK(fa.pads[0].left_x >= -1.0f && fa.pads[0].left_x <= 1.0f);
    }
    EMBER_CHECK(differs);
    EMBER_CHECK(keys > 0);
}

EMBER_TEST(InputReplay, ReplayThroughUserFolder)
{
    const char* path = "user/replay-test.einp";
    const mem::Stats before = mem::tag_stats(mem::Tag::Input);

    Pads pads;
    Keyboard keyboard;

    // Record 120 synthetic frames with a hash each, then play them back and check the hashes.
    {
        InputReplay replay{ &pads, &keyboard };
        EMBER_CHECK_EQ(mem::tag_stats(mem::Tag::Input).count, before.count); // nothing until a recording
        replay.use_synthetic(5);
        EMBER_REQUIRE(replay.record_to(path, 16 * 1024));
        for (u32 frame = 0; frame < 120; ++frame)
        {
            EMBER_REQUIRE(replay.begin_frame(frame));
            replay.end_frame(frame, 0xAB00u + pads.state(PadPort::Port0).held);
        }
        EMBER_CHECK_EQ(replay.stop(), 0);
    }

    // Playback with the same state: every hash matches, then the recording runs out.
    {
        Pads played_pads;
        Keyboard played_keyboard;
        InputReplay replay{ &played_pads, &played_keyboard };
        EMBER_REQUIRE(replay.play_from(path));
        u32 frame = 0;
        while (replay.begin_frame(frame))
        {
            replay.end_frame(frame, 0xAB00u + played_pads.state(PadPort::Port0).held);
            ++frame;
        }
        EMBER_CHECK_EQ(frame, 120u);
        EMBER_CHECK_EQ(replay.hashes_checked(), 120u);
        EMBER_CHECK_EQ(replay.stop(), 0);
    }

    // A state that differs from frame 50: the first mismatch is reported, and the exit code is 1.
    {
        Pads played_pads;
        InputReplay replay{ &played_pads, nullptr };
        EMBER_REQUIRE(replay.play_from(path));
        u32 frame = 0;
        while (replay.begin_frame(frame))
        {
            replay.end_frame(frame, 0xAB00u + played_pads.state(PadPort::Port0).held + (frame >= 50 ? 1u : 0u));
            ++frame;
        }
        EMBER_CHECK(replay.mismatch());
        EMBER_CHECK_EQ(replay.mismatch_frame(), 50u);
        EMBER_CHECK_EQ(replay.stop(), 1);
    }

    EMBER_CHECK_EQ(mem::tag_stats(mem::Tag::Input).count, before.count);
    EMBER_CHECK(sys::fs::remove(path));
}
