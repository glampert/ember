// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: replay.hpp
// Brief: Input recording and playback (system.md §5): `.einp` files of what a game saw each
//        frame, played back where the devices are read, with an optional per-frame state hash
//        that playback checks. Shared code; a game links it only by naming InputReplay.
//
//   class MyGame final : public game::Game {
//       sys::input::Pads m_pads;  sys::input::Keyboard m_keyboard;
//       sys::input::InputReplay m_replay{ &m_pads, &m_keyboard };
//       game::InputHook& input_hook() override { return m_replay; }
//       u64 state_hash() const override { ... } // optional
//   };
//
//   --record-input user/x.einp [--record-input-kib N]   record what the game sees
//   --play-input user/x.einp                            play it back instead of the devices;
//                                                       the run ends with it, exit code 1 on a
//                                                       state hash that differs
//   --synthetic-input SEED                              seeded made-up input instead of the
//                                                       devices (recordable): tests without hands
//
// What is recorded is the state the game saw: the pads after the dead zone and invert_y (an
// invert toggled in play is itself recorded input), the keyboard's events. Edges come back from
// consecutive held sets. Deterministic per platform, not across: the input transfers, but EE and
// host float rounding differ, so state hashes are per platform.
// ================================================================================================
#pragma once

#include "ember/engine/bits.hpp"
#include "ember/engine/config.hpp"
#include "ember/engine/containers/array.hpp"
#include "ember/engine/game/input_hook.hpp"
#include "ember/engine/sys/input/keyboard.hpp"
#include "ember/engine/sys/input/pads.hpp"

#include <span>

namespace ember::sys::fs
{
class AsyncReader;
}

namespace ember::sys::input
{

// What the game saw in one frame.
struct InputFrame
{
    PadSnapshot pads[kPadPorts];
    KeyEvent keys[kMaxKeyEvents];
    u32 key_count = 0;
    u64 state_hash = 0; // 0: none
};

// The `.einp` format, version 1, little-endian (D-53).
//   header, 32 bytes: magic "EINP", version u16, flags u16, platform u8 (Platform), tick rate u8,
//                     reserved u16, frame count u32, payload bytes u32, payload CRC-32, reserved
//   per frame: a change mask u8 (kChange*), then for each changed pad a field mask u8
//              (kField*) and those fields (flags u8, held u16, sticks as f32 bit patterns), then
//              the keys (count u8, then usage u8 and down u8 each), then the hash u64.
namespace einp
{

constexpr u32 kMagic = make_4cc('E', 'I', 'N', 'P');
constexpr u16 kVersion = 1;
constexpr u32 kHeaderBytes = 32;

constexpr u16 kFlagPads = 1u << 0;
constexpr u16 kFlagKeyboard = 1u << 1;
constexpr u16 kFlagHashes = 1u << 2;

constexpr u8 kChangePad0 = 1u << 0;
constexpr u8 kChangePad1 = 1u << 1;
constexpr u8 kChangeKeys = 1u << 2;
constexpr u8 kChangeHash = 1u << 3;

constexpr u8 kFieldFlags = 1u << 0; // connected, analog, rumble
constexpr u8 kFieldHeld = 1u << 1;
constexpr u8 kFieldLeftX = 1u << 2;
constexpr u8 kFieldLeftY = 1u << 3;
constexpr u8 kFieldRightX = 1u << 4;
constexpr u8 kFieldRightY = 1u << 5;

// The largest encoded frame: the masks, both pads with every field, a full key list, the hash.
constexpr u32 kMaxFrameBytes = 1 + kPadPorts * (1 + 1 + 2 + 4 * 4) + 1 + kMaxKeyEvents * 2 + 8;

struct Header
{
    u16 version = kVersion;
    u16 flags = 0;
    Platform platform = kPlatform;
    u8 tick_rate = 60;
    u32 frame_count = 0;
    u32 payload_bytes = 0;
    u32 payload_crc = 0;
};

void write_header(const Header& header, u8 (&out)[kHeaderBytes]);

// Why a file is refused; null when it is fine. file is the whole file.
const char* read_header(std::span<const u8> file, Header& out);

// One frame against the one before it (a zeroed InputFrame before the first). Returns the bytes
// written into out, which must hold kMaxFrameBytes.
u32 encode_frame(const InputFrame& previous, const InputFrame& frame, std::span<u8> out);

// One frame from payload[offset], on top of the one before it; offset moves past it. False for a
// frame that runs past the payload or holds an impossible value.
bool decode_frame(std::span<const u8> payload, u32& offset, const InputFrame& previous, InputFrame& out);

} // namespace einp

// Frames into a buffer allocated by begin() (mem::Tag::Input), then one file write.
class InputRecorder final
{
public:
    // flags: einp::kFlag*. False when the buffer cannot be allocated.
    bool begin(u32 capacity_bytes, u16 flags);
    void reset(); // frees the buffer

    // False once the buffer is full: the recording stops there (warned once).
    bool record(const InputFrame& frame);

    // The header and the frames so far, at path (user/...).
    bool write(const char* path) const;

    // The whole file in memory, for tests: header + payload.
    u32 file_bytes(std::span<u8> out) const;

    bool active() const { return m_buffer.capacity() != 0; }
    bool full() const { return m_full; }
    u32 frame_count() const { return m_header.frame_count; }
    u32 payload_bytes() const { return m_buffer.size(); }

private:
    // The header for the frames so far: their size and CRC-32.
    void finished_header(u8 (&out)[einp::kHeaderBytes]) const;

    Array<u8> m_buffer;
    einp::Header m_header;
    InputFrame m_previous;
    bool m_full = false;
};

// A recording read whole into memory (mem::Tag::Input), frame after frame.
class InputPlayer final
{
public:
    bool open(const char* path);
    bool load(std::span<const u8> file); // for tests: a copy of a file in memory
    void reset();

    // The next frame; false at the end or at a damaged frame (logged, damaged()).
    bool next(InputFrame& frame);

    bool active() const { return m_file.capacity() != 0; }
    bool damaged() const { return m_damaged; }
    u32 frame_count() const { return m_header.frame_count; }
    const einp::Header& header() const { return m_header; }
    u32 frames_played() const { return m_played; }

private:
    Array<u8> m_file;
    einp::Header m_header;
    InputFrame m_previous;
    u32 m_offset = 0;
    u32 m_played = 0;
    bool m_damaged = false;
};

// Made-up input from a seed: pad 0 connected and analog, its sticks wandering towards targets
// that change every half second, buttons going down and up at random, now and then a letter key.
// The same seed gives the same frames on every platform: integer xorshift, and stick values that
// are multiples of 1/1024 moving in steps of 1/64, which every float unit adds exactly.
class SyntheticInput final
{
public:
    explicit SyntheticInput(u32 seed = 1);
    void next(InputFrame& frame);

private:
    u32 random();
    f32 random_axis();

    u32 m_state;
    u32 m_frame = 0;
    f32 m_targets[4] = {};
    f32 m_sticks[4] = {};
    u32 m_held = 0;
    Key m_key = Key::None;
    u32 m_key_frames = 0;
};

// The game hook (engine/game/input_hook.hpp): updates the devices, records them, or plays a
// recording or synthetic input back into them instead. Allocates nothing unless a recording or
// a playback starts.
class InputReplay final : public game::InputHook
{
public:
    InputReplay(Pads* pads, Keyboard* keyboard);

    // The game's background reader, so the keyboard skips polls while it reads (Keyboard::update).
    void set_loader(const fs::AsyncReader* loader) { m_loader = loader; }

    // What the hook's start() does from the command line, for code that drives it directly (a
    // smoketest). Each before start().
    bool record_to(const char* path, u32 capacity_bytes);
    bool play_from(const char* path);
    void use_synthetic(u32 seed);

    bool start() override;
    bool begin_frame(u32 frame) override;
    void end_frame(u32 frame, u64 state_hash) override;
    int stop() override;

    bool playing() const { return m_player.active(); }
    bool recording() const { return m_recorder.active(); }
    u32 hashes_checked() const { return m_hashes_checked; }
    bool mismatch() const { return m_mismatch; }
    u32 mismatch_frame() const { return m_mismatch_frame; }

private:
    void read_devices(InputFrame& frame) const;
    void apply(const InputFrame& frame);

    Pads* m_pads;
    Keyboard* m_keyboard;
    const fs::AsyncReader* m_loader = nullptr;

    InputRecorder m_recorder;
    InputPlayer m_player;
    SyntheticInput m_synthetic;
    bool m_use_synthetic = false;
    const char* m_record_path = nullptr;

    InputFrame m_frame;
    u32 m_hashes_recorded = 0;
    u32 m_hashes_checked = 0;
    bool m_mismatch = false;
    u32 m_mismatch_frame = 0;
};

} // namespace ember::sys::input
