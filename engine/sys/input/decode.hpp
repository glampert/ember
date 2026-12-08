// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: decode.hpp
// Brief: The platform-independent half of input: turning what libpad, ps2kbd and glfw report into
//        PadState and keys. Pure functions, unit-tested on both platforms; only engine/sys/input/
//        and the platform input code include this header.
// ================================================================================================
#pragma once

#include "ember/engine/sys/input/keys.hpp"
#include "ember/engine/sys/input/pads.hpp"

namespace ember::sys::input::detail
{

// libpad's padButtonStatus.btns: active low (a pressed button reads 0), in libpad's PAD_* bits.
u32 decode_ps2_buttons(u16 raw);

// A stick byte (0..255, centre 128) to [-1, 1]: (raw - 128) / 127, clamped, then the dead zone:
// 0 inside it, rescaled outside so the value ramps up from 0 at its edge.
f32 decode_ps2_axis(u8 raw, f32 dead_zone);

// The same dead zone on an axis already in [-1, 1] (glfw's).
f32 apply_dead_zone(f32 value, f32 dead_zone);

// Both sticks from axes in [-1, 1] (x right, y down): the dead zone on each axis, then y negated
// when inverted.
void set_sticks(PadState& state, f32 left_x, f32 left_y, f32 right_x, f32 right_y, const PadsConfig& config);

// A new held set: pressed and released are the differences from the last one.
void apply_buttons(PadState& state, u32 held);

// Nothing held, sticks centred, no edges left over: a pad that went away releases everything
// (the release shows as `released`).
void release_all(PadState& state);

// glfw's gamepad state (GLFWgamepadstate: 15 buttons, 6 axes in glfw's order) to PadButton bits.
// The triggers (axes 4 and 5, -1 at rest) count as L2/R2 past halfway.
constexpr u32 kGlfwGamepadButtons = 15;
constexpr u32 kGlfwGamepadAxes = 6;
u32 decode_glfw_buttons(const u8 (&buttons)[kGlfwGamepadButtons], const f32 (&axes)[kGlfwGamepadAxes]);

// A glfw key code (GLFW_KEY_*) to its USB HID usage; Key::None for one without.
Key glfw_key_to_key(int glfw_key);

} // namespace ember::sys::input::detail
