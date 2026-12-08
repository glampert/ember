// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: pads.cpp
// Brief: Pads on PC (engine/sys/input/pads.hpp): glfw's gamepads (joysticks with a gamepad
//        mapping, from glfw's built-in SDL database), the first two connected in the two ports.
//        A gamepad keeps its port until it disconnects. glfw has no rumble: set_rumble does
//        nothing and PadState::rumble stays false.
// ================================================================================================

#include "ember/engine/sys/input/pads.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/sys/input/decode.hpp"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

namespace ember::sys::input
{
namespace
{

static_assert(GLFW_GAMEPAD_BUTTON_LAST + 1 == static_cast<int>(detail::kGlfwGamepadButtons));
static_assert(GLFW_GAMEPAD_AXIS_LAST + 1 == static_cast<int>(detail::kGlfwGamepadAxes));
static_assert(GLFW_GAMEPAD_BUTTON_CROSS == 0 && GLFW_GAMEPAD_BUTTON_BACK == 6 && GLFW_GAMEPAD_BUTTON_DPAD_LEFT == 14);
static_assert(GLFW_GAMEPAD_AXIS_LEFT_TRIGGER == 4 && GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER == 5);

constexpr int kNoJoystick = -1;

static int s_joysticks[kPadPorts] = { kNoJoystick, kNoJoystick };
static bool s_in_use = false;

bool assigned(int joystick)
{
    for (const int port_joystick : s_joysticks)
    {
        if (port_joystick == joystick)
        {
            return true;
        }
    }
    return false;
}

} // namespace

EMBER_COLD_FN bool Pads::init(const PadsConfig& config)
{
    EMBER_VERIFY_MSG(!m_initialized && !s_in_use, "one Pads at a time");

    m_config = config;
    for (u32 port = 0; port < kPadPorts; ++port)
    {
        m_states[port] = PadState{};
        s_joysticks[port] = kNoJoystick;
    }

    s_in_use = true;
    m_initialized = true;
    log::info(log::Channel::Input, "pads: glfw gamepads in %u ports", kPadPorts);
    return true;
}

EMBER_COLD_FN void Pads::shutdown()
{
    if (!m_initialized)
    {
        return;
    }

    for (u32 port = 0; port < kPadPorts; ++port)
    {
        m_states[port] = PadState{};
        s_joysticks[port] = kNoJoystick;
    }
    s_in_use = false;
    m_initialized = false;
}

void Pads::update()
{
    if (!m_initialized)
    {
        return;
    }

    // Gone ones first, so a port they free can take a new one this update.
    for (u32 port = 0; port < kPadPorts; ++port)
    {
        PadState& pad = m_states[port];
        pad.pressed = 0;
        pad.released = 0;
        if (s_joysticks[port] != kNoJoystick && glfwJoystickIsGamepad(s_joysticks[port]) == GLFW_FALSE)
        {
            detail::release_all(pad);
            pad.connected = false;
            pad.analog = false;
            s_joysticks[port] = kNoJoystick;
            log::info(log::Channel::Input, "pads: port %u: disconnected", port + 1);
        }
    }

    for (int joystick = GLFW_JOYSTICK_1; joystick <= GLFW_JOYSTICK_LAST; ++joystick)
    {
        if (assigned(joystick) || glfwJoystickIsGamepad(joystick) == GLFW_FALSE)
        {
            continue;
        }

        for (u32 port = 0; port < kPadPorts; ++port)
        {
            if (s_joysticks[port] == kNoJoystick)
            {
                s_joysticks[port] = joystick;
                const char* name = glfwGetGamepadName(joystick);
                log::info(log::Channel::Input, "pads: port %u: connected (%s)", port + 1,
                          name != nullptr ? name : "gamepad");
                break;
            }
        }
    }

    for (u32 port = 0; port < kPadPorts; ++port)
    {
        GLFWgamepadstate gamepad;
        PadState& pad = m_states[port];
        if (s_joysticks[port] == kNoJoystick || glfwGetGamepadState(s_joysticks[port], &gamepad) == GLFW_FALSE)
        {
            continue;
        }

        pad.connected = true;
        pad.analog = true;
        detail::apply_buttons(pad, detail::decode_glfw_buttons(gamepad.buttons, gamepad.axes));
        detail::set_sticks(pad, gamepad.axes[GLFW_GAMEPAD_AXIS_LEFT_X], gamepad.axes[GLFW_GAMEPAD_AXIS_LEFT_Y],
                           gamepad.axes[GLFW_GAMEPAD_AXIS_RIGHT_X], gamepad.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y], m_config);
    }
}

void Pads::set_rumble(PadPort, bool, u8)
{
    // glfw has no force feedback.
}

} // namespace ember::sys::input
