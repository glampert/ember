// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: pads.hpp
// Brief: Game pads in both controller ports (system.md §5): buttons with press and release edges,
//        both sticks with a dead zone, rumble. PS2: libpad over the boot ROM's SIO2MAN/PADMAN
//        (engine/ps2/sys/input/pads.cpp). PC: glfw's gamepads, the first two connected taking the
//        two ports (engine/pc/sys/input/pads.cpp).
//
// Opt-in: a game that never calls Pads::init loads no pad driver and links no pad code
// (--gc-sections drops it). One Pads at a time; main thread only (libpad's calls have no lock,
// glfw's must be on the main thread).
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::sys::input
{

enum class PadButton : u8
{
    Up,
    Down,
    Left,
    Right,
    Cross,
    Circle,
    Square,
    Triangle,
    L1,
    R1,
    L2,
    R2,
    L3,
    R3,
    Start,
    Select,
    Count,
};

constexpr u32 kPadButtons = static_cast<u32>(PadButton::Count);

constexpr u32 pad_button_bit(PadButton button)
{
    return 1u << static_cast<u32>(button);
}

const char* pad_button_name(PadButton button); // "Cross", "L1", ...

// The console's controller ports 1 and 2. No multitap: slot 0 of each.
enum class PadPort : u8
{
    Port0,
    Port1,
};

constexpr u32 kPadPorts = 2;

constexpr u32 pad_index(PadPort port)
{
    return static_cast<u32>(port);
}

struct PadState
{
    bool connected = false;
    bool analog = false; // the sticks are valid (a DualShock or analog pad)
    bool rumble = false; // it has motors (never on PC: glfw has no rumble)

    u32 held = 0;     // a bit per PadButton (pad_button_bit)
    u32 pressed = 0;  // went down in the last update
    u32 released = 0; // went up in the last update

    // [-1, 1], the dead zone applied. x grows right; y grows down, or up with invert_y.
    f32 left_x = 0.0f;
    f32 left_y = 0.0f;
    f32 right_x = 0.0f;
    f32 right_y = 0.0f;

    bool is_held(PadButton button) const { return (held & pad_button_bit(button)) != 0; }
    bool was_pressed(PadButton button) const { return (pressed & pad_button_bit(button)) != 0; }
    bool was_released(PadButton button) const { return (released & pad_button_bit(button)) != 0; }
};

// What a game saw of one pad in one frame, without the edges (they come from consecutive held
// sets): an input recording's unit (engine/sys/input/replay.hpp).
struct PadSnapshot
{
    bool connected = false;
    bool analog = false;
    bool rumble = false;
    u32 held = 0;
    f32 left_x = 0.0f;
    f32 left_y = 0.0f;
    f32 right_x = 0.0f;
    f32 right_y = 0.0f;
};

struct PadsConfig
{
    // Per axis: 0 inside it, then rescaled to ramp up from 0. A worn DualShock 2 can rest more
    // than 0.15 off centre (iop.md).
    f32 dead_zone = 0.25f;
    bool invert_y = false; // both sticks: y grows up
};

class Pads final
{
public:
    Pads() = default;
    ~Pads() { shutdown(); }

    Pads(const Pads&) = delete;
    Pads& operator=(const Pads&) = delete;

    // Starts the pad driver (PS2: the ROM's SIO2MAN and PADMAN, then libpad) and opens both
    // ports. From Game::init or later. False when the driver did not start: every port then
    // reports disconnected.
    bool init(const PadsConfig& config = {});

    // Motors off, ports closed.
    void shutdown();
    bool initialized() const { return m_initialized; }

    // Once a frame, before the game reads the pads: connects, disconnects, reads.
    void update();

    bool is_connected(PadPort port) const { return m_states[pad_index(port)].connected; }
    const PadState& state(PadPort port) const { return m_states[pad_index(port)]; }

    // From the next update (an options menu's "invert look").
    void set_invert_y(bool invert) { m_config.invert_y = invert; }
    bool invert_y() const { return m_config.invert_y; }

    // The small motor runs or not; the large one at a speed (0 stops it). Sent to the pad only
    // when a value changes (each send is a blocking IOP call on the PS2); ignored without motors.
    void set_rumble(PadPort port, bool small_motor, u8 large_motor);

    // Input playback (replay.hpp): what a port reports, without its edges; and a port set to a
    // recorded snapshot instead of an update, the edges from the held bits before it.
    PadSnapshot snapshot(PadPort port) const;
    void replace_state(PadPort port, const PadSnapshot& snapshot);

private:
    PadsConfig m_config;
    PadState m_states[kPadPorts];
    bool m_initialized = false;
};

} // namespace ember::sys::input
