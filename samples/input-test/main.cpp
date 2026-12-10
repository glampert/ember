// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: input-test: both pads and the keyboard (system.md §5). It logs every button and key going
//        down and up, sticks crossing half way, and pads connecting and going away, and paints the
//        screen in the colour of the input held last (each button of each port and each key has
//        its own); the sticks brighten it. Holding L2 runs a pad's small motor and R2 its large
//        one; Triangle toggles inverted Y (the stick log shows the flip); Start + Select quits.
//        The devices go through the engine's input hook (D-53), so a session can be recorded and
//        played back: the same lines and colours again.
//
//   input-test [--frames N] [--record-input user/mine.einp | --play-input user/mine.einp]
// ================================================================================================

#include "ember/engine/float_conv.hpp"
#include "ember/engine/game/game.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/sys/input.hpp"
#include "ember/engine/sys/input/replay.hpp"

using namespace ember;
using sys::input::Key;
using sys::input::PadButton;
using sys::input::PadPort;

namespace
{

constexpr PadPort kPorts[] = { PadPort::Port0, PadPort::Port1 };
constexpr u32 kNoInput = 0xFFFFFFFFu;
constexpr u32 kKeyInputs = sys::input::kPadPorts * sys::input::kPadButtons; // keys follow the buttons
constexpr f32 kStickLogAt = 0.5f;
constexpr u8 kLargeMotor = 0xC0;

// An input's identity: a button of a port, or a key.
u32 button_input(u32 port, PadButton button)
{
    return port * sys::input::kPadButtons + static_cast<u32>(button);
}

u32 key_input(Key key)
{
    return kKeyInputs + sys::input::key_usage(key);
}

// A colour per input: hues spread by the golden ratio, so neighbours differ.
Color input_color(u32 input)
{
    const f32 hue = static_cast<f32>((input * 40503u) % 65536u) / 65536.0f * 6.0f; // 0..6
    const u32 sector = static_cast<u32>(hue);
    const f32 f = hue - static_cast<f32>(sector);
    const u8 high = 0xE0;
    const u8 low = 0x30;
    const u8 rise = static_cast<u8>(static_cast<f32>(low) + f * static_cast<f32>(high - low));
    const u8 fall = static_cast<u8>(static_cast<f32>(high) - f * static_cast<f32>(high - low));
    switch (sector % 6)
    {
    case 0: return Color::opaque(high, rise, low);
    case 1: return Color::opaque(fall, high, low);
    case 2: return Color::opaque(low, high, rise);
    case 3: return Color::opaque(low, fall, high);
    case 4: return Color::opaque(rise, low, high);
    default: return Color::opaque(high, low, fall);
    }
}

// -1, 0 or 1: which side of half way an axis is on.
s32 zone(f32 value)
{
    return value <= -kStickLogAt ? -1 : (value >= kStickLogAt ? 1 : 0);
}

u8 brighten(u8 channel, f32 amount)
{
    const f32 value = static_cast<f32>(channel) + amount * 255.0f;
    return static_cast<u8>(value > 255.0f ? 255.0f : value);
}

} // namespace

class InputTest final : public game::Game
{
public:
    game::Config config() const override
    {
        game::Config config;
        config.title = "Ember: input-test";
        config.user_folder = "input-test";
        return config;
    }

    bool init() override
    {
        const bool pads = m_pads.init();
        const bool keyboard = m_keyboard.init(); // PS2: before the embedded driver is released
        log::info(log::Channel::Game, "input-test: pads %s, keyboard %s", pads ? "ready" : "unavailable",
                  keyboard ? "ready" : "unavailable");
        return true;
    }

    void shutdown() override
    {
        m_pads.shutdown();
        m_keyboard.shutdown();
    }

    // run updates the devices, records or plays them back, before every update (D-53).
    game::InputHook& input_hook() override { return m_replay; }

    void update(const game::FrameInfo&) override
    {
        for (u32 port = 0; port < sys::input::kPadPorts; ++port)
        {
            update_pad(port);
        }

        for (const sys::input::KeyEvent& event : m_keyboard.events())
        {
            log::info(log::Channel::Game, "input-test: key: %s %s", sys::input::key_name(event.key),
                      event.down ? "down" : "up");
            changed(key_input(event.key), event.down);
        }
    }

    void render(renderer::Renderer& renderer) override
    {
        Color color = m_active != kNoInput ? input_color(m_active) : Color::opaque(0x30, 0x30, 0x30);

        // The sticks brighten whatever is shown.
        f32 stick = 0.0f;
        for (const PadPort port : kPorts)
        {
            const sys::input::PadState& pad = m_pads.state(port);
            stick += (pad.left_x < 0 ? -pad.left_x : pad.left_x) + (pad.left_y < 0 ? -pad.left_y : pad.left_y) +
                     (pad.right_x < 0 ? -pad.right_x : pad.right_x) + (pad.right_y < 0 ? -pad.right_y : pad.right_y);
        }
        const f32 amount = stick * 0.1f;
        renderer.set_clear_color(
            Color::opaque(brighten(color.r, amount), brighten(color.g, amount), brighten(color.b, amount)));
    }

private:
    void update_pad(u32 port)
    {
        const PadPort pad_port = kPorts[port];
        const sys::input::PadState& pad = m_pads.state(pad_port);
        if (pad.connected != m_was_connected[port])
        {
            m_was_connected[port] = pad.connected;
            log::info(log::Channel::Game, "input-test: pad %u: %s%s%s", port + 1, pad.connected ? "connected" : "gone",
                      pad.connected && pad.analog ? ", analog" : "", pad.connected && pad.rumble ? ", motors" : "");
        }

        for (u32 index = 0; index < sys::input::kPadButtons; ++index)
        {
            const PadButton button = static_cast<PadButton>(index);
            if (pad.was_pressed(button) || pad.was_released(button))
            {
                log::info(log::Channel::Game, "input-test: pad %u: %s %s", port + 1,
                          sys::input::pad_button_name(button), pad.was_pressed(button) ? "down" : "up");
                changed(button_input(port, button), pad.was_pressed(button));
            }
        }

        if (pad.was_pressed(PadButton::Triangle))
        {
            m_pads.set_invert_y(!m_pads.invert_y());
            log::info(log::Channel::Game, "input-test: invert Y %s", m_pads.invert_y() ? "on" : "off");
        }

        if (pad.is_held(PadButton::Start) && pad.is_held(PadButton::Select))
        {
            log::info(log::Channel::Game, "input-test: Start + Select: quitting");
            request_quit();
        }

        m_pads.set_rumble(pad_port, pad.is_held(PadButton::L2), pad.is_held(PadButton::R2) ? kLargeMotor : 0);
        log_stick(port, "left", pad.left_x, pad.left_y, m_left_zone[port]);
        log_stick(port, "right", pad.right_x, pad.right_y, m_right_zone[port]);
    }

    // Once per crossing of half way, in the stick's physical direction (up is y < 0, or y > 0
    // with inverted Y), with the value the game sees.
    void log_stick(u32 port, const char* stick, f32 x, f32 y, s32 (&zones)[2])
    {
        const s32 x_zone = zone(x);
        const s32 y_zone = zone(y);
        char value[kMaxFloatChars];
        if (x_zone != zones[0] && x_zone != 0)
        {
            format_f32(x, value, sizeof(value));
            log::info(log::Channel::Game, "input-test: pad %u: %s stick %s (x %s)", port + 1, stick,
                      x_zone < 0 ? "left" : "right", value);
        }
        if (y_zone != zones[1] && y_zone != 0)
        {
            const bool up = m_pads.invert_y() ? y_zone > 0 : y_zone < 0;
            format_f32(y, value, sizeof(value));
            log::info(log::Channel::Game, "input-test: pad %u: %s stick %s (y %s)", port + 1, stick, up ? "up" : "down",
                      value);
        }
        zones[0] = x_zone;
        zones[1] = y_zone;
    }

    // The colour follows the last input pressed while it is held, then any other still held.
    void changed(u32 input, bool down)
    {
        if (down)
        {
            m_active = input;
            return;
        }
        if (input == m_active)
        {
            m_active = any_held();
        }
    }

    u32 any_held() const
    {
        for (u32 port = 0; port < sys::input::kPadPorts; ++port)
        {
            const u32 held = m_pads.state(kPorts[port]).held;
            for (u32 index = 0; index < sys::input::kPadButtons; ++index)
            {
                if ((held & (1u << index)) != 0)
                {
                    return button_input(port, static_cast<PadButton>(index));
                }
            }
        }
        for (u32 usage = 0; usage < sys::input::kKeyCount; ++usage)
        {
            if (m_keyboard.is_held(static_cast<Key>(usage)))
            {
                return key_input(static_cast<Key>(usage));
            }
        }
        return kNoInput;
    }

    sys::input::Pads m_pads;
    sys::input::Keyboard m_keyboard;
    sys::input::InputReplay m_replay{ &m_pads, &m_keyboard };
    u32 m_active = kNoInput;
    bool m_was_connected[sys::input::kPadPorts] = {};
    s32 m_left_zone[sys::input::kPadPorts][2] = {};
    s32 m_right_zone[sys::input::kPadPorts][2] = {};
};

EMBER_IMPL_GAME_MAIN(InputTest)
