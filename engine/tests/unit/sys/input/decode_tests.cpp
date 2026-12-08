// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: decode_tests.cpp
// Brief: Input's shared half (engine/sys/input/decode.hpp, input.cpp) on both platforms: libpad's
//        active-low buttons, stick bytes and the dead zone, press and release edges, glfw's
//        gamepad and key tables, key and button names, and Keyboard's event list. The drivers
//        themselves run in samples/input-test (PCSX2, PC).
// ================================================================================================

#include "ember/engine/sys/input.hpp"
#include "ember/engine/sys/input/decode.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;
using namespace ember::sys::input;

namespace
{

// A libpad btns value with these buttons pressed (active low).
u16 ps2_raw(std::initializer_list<u16> pressed_bits)
{
    u16 raw = 0xFFFF;
    for (const u16 bit : pressed_bits)
    {
        raw = static_cast<u16>(raw & ~bit);
    }
    return raw;
}

} // namespace

EMBER_TEST(InputDecode, Ps2ButtonsAreActiveLow)
{
    EMBER_CHECK_EQ(detail::decode_ps2_buttons(0xFFFF), 0u);

    struct Case
    {
        u16 bit;
        PadButton button;
    };
    // libpad.h's PAD_* bits.
    const Case cases[] = {
        { 0x0001, PadButton::Select },   { 0x0002, PadButton::L3 },     { 0x0004, PadButton::R3 },
        { 0x0008, PadButton::Start },    { 0x0010, PadButton::Up },     { 0x0020, PadButton::Right },
        { 0x0040, PadButton::Down },     { 0x0080, PadButton::Left },   { 0x0100, PadButton::L2 },
        { 0x0200, PadButton::R2 },       { 0x0400, PadButton::L1 },     { 0x0800, PadButton::R1 },
        { 0x1000, PadButton::Triangle }, { 0x2000, PadButton::Circle }, { 0x4000, PadButton::Cross },
        { 0x8000, PadButton::Square },
    };
    for (const Case& entry : cases)
    {
        EMBER_CHECK_EQ(detail::decode_ps2_buttons(ps2_raw({ entry.bit })), pad_button_bit(entry.button));
    }

    EMBER_CHECK_EQ(detail::decode_ps2_buttons(0x0000), (1u << kPadButtons) - 1u); // everything held
    EMBER_CHECK_EQ(detail::decode_ps2_buttons(ps2_raw({ 0x4000, 0x0008 })),
                   pad_button_bit(PadButton::Cross) | pad_button_bit(PadButton::Start));
}

EMBER_TEST(InputDecode, Ps2Axes)
{
    // Without a dead zone: (raw - 128) / 127, clamped at the low end.
    EMBER_CHECK_EQ(detail::decode_ps2_axis(128, 0.0f), 0.0f);
    EMBER_CHECK_EQ(detail::decode_ps2_axis(255, 0.0f), 1.0f);
    EMBER_CHECK_EQ(detail::decode_ps2_axis(1, 0.0f), -1.0f);
    EMBER_CHECK_EQ(detail::decode_ps2_axis(0, 0.0f), -1.0f);
    EMBER_CHECK_NEAR(detail::decode_ps2_axis(127, 0.0f), -1.0f / 127.0f, 1e-6f);

    // The dead zone: 0 inside, then ramping from 0, reaching 1 at the end.
    EMBER_CHECK_EQ(detail::decode_ps2_axis(128 + 31, 0.25f), 0.0f); // 0.244: inside
    EMBER_CHECK_EQ(detail::decode_ps2_axis(128 - 31, 0.25f), 0.0f);
    const f32 just_out = detail::decode_ps2_axis(128 + 33, 0.25f); // 0.260
    EMBER_CHECK(just_out > 0.0f && just_out < 0.02f);
    EMBER_CHECK_EQ(detail::decode_ps2_axis(255, 0.25f), 1.0f);
    EMBER_CHECK_EQ(detail::decode_ps2_axis(0, 0.25f), -1.0f);
    EMBER_CHECK_NEAR(detail::apply_dead_zone(0.625f, 0.25f), 0.5f, 1e-6f);
    EMBER_CHECK_NEAR(detail::apply_dead_zone(-0.625f, 0.25f), -0.5f, 1e-6f);
}

EMBER_TEST(InputDecode, SticksAndInvertY)
{
    PadState pad;
    PadsConfig config;
    detail::set_sticks(pad, 0.625f, -0.625f, -1.0f, 0.1f, config);
    EMBER_CHECK_NEAR(pad.left_x, 0.5f, 1e-6f);
    EMBER_CHECK_NEAR(pad.left_y, -0.5f, 1e-6f); // up
    EMBER_CHECK_EQ(pad.right_x, -1.0f);
    EMBER_CHECK_EQ(pad.right_y, 0.0f); // inside the dead zone

    // Inverted: both sticks' y flip, x does not.
    config.invert_y = true;
    detail::set_sticks(pad, 0.625f, -0.625f, -1.0f, 1.0f, config);
    EMBER_CHECK_NEAR(pad.left_x, 0.5f, 1e-6f);
    EMBER_CHECK_NEAR(pad.left_y, 0.5f, 1e-6f);
    EMBER_CHECK_EQ(pad.right_x, -1.0f);
    EMBER_CHECK_EQ(pad.right_y, -1.0f);

    // No dead zone.
    config.dead_zone = 0.0f;
    config.invert_y = false;
    detail::set_sticks(pad, 0.1f, 0.2f, 0.3f, 0.4f, config);
    EMBER_CHECK_EQ(pad.left_x, 0.1f);
    EMBER_CHECK_EQ(pad.right_y, 0.4f);
}

EMBER_TEST(InputDecode, EdgesAcrossUpdates)
{
    PadState pad;
    const u32 cross = pad_button_bit(PadButton::Cross);
    const u32 l1 = pad_button_bit(PadButton::L1);

    detail::apply_buttons(pad, cross);
    EMBER_CHECK(pad.is_held(PadButton::Cross) && pad.was_pressed(PadButton::Cross));
    EMBER_CHECK_EQ(pad.released, 0u);

    // Held on: no new press.
    detail::apply_buttons(pad, cross | l1);
    EMBER_CHECK(!pad.was_pressed(PadButton::Cross));
    EMBER_CHECK(pad.was_pressed(PadButton::L1));

    detail::apply_buttons(pad, l1);
    EMBER_CHECK(pad.was_released(PadButton::Cross));
    EMBER_CHECK_EQ(pad.pressed, 0u);

    // A pad that goes away releases everything and centres its sticks.
    pad.left_x = 0.7f;
    pad.right_y = -0.3f;
    detail::release_all(pad);
    EMBER_CHECK_EQ(pad.held, 0u);
    EMBER_CHECK_EQ(pad.released, l1);
    EMBER_CHECK_EQ(pad.left_x, 0.0f);
    EMBER_CHECK_EQ(pad.right_y, 0.0f);
}

EMBER_TEST(InputDecode, GlfwGamepads)
{
    u8 buttons[detail::kGlfwGamepadButtons] = {};
    f32 axes[detail::kGlfwGamepadAxes] = { 0.0f, 0.0f, 0.0f, 0.0f, -1.0f, -1.0f }; // triggers at rest
    EMBER_CHECK_EQ(detail::decode_glfw_buttons(buttons, axes), 0u);

    // glfw's order: A B X Y LB RB Back Start Guide LThumb RThumb Up Right Down Left.
    const PadButton expected[] = { PadButton::Cross, PadButton::Circle, PadButton::Square, PadButton::Triangle,
                                   PadButton::L1,    PadButton::R1,     PadButton::Select, PadButton::Start,
                                   PadButton::Count, PadButton::L3,     PadButton::R3,     PadButton::Up,
                                   PadButton::Right, PadButton::Down,   PadButton::Left };
    for (u32 i = 0; i < detail::kGlfwGamepadButtons; ++i)
    {
        std::memset(buttons, 0, sizeof(buttons));
        buttons[i] = 1;
        const u32 want = expected[i] == PadButton::Count ? 0u : pad_button_bit(expected[i]); // guide: none
        EMBER_CHECK_EQ(detail::decode_glfw_buttons(buttons, axes), want);
    }

    // Triggers count past halfway.
    std::memset(buttons, 0, sizeof(buttons));
    axes[4] = -0.1f;
    axes[5] = 0.1f;
    EMBER_CHECK_EQ(detail::decode_glfw_buttons(buttons, axes), pad_button_bit(PadButton::R2));
    axes[4] = 1.0f;
    EMBER_CHECK_EQ(detail::decode_glfw_buttons(buttons, axes),
                   pad_button_bit(PadButton::L2) | pad_button_bit(PadButton::R2));
}

EMBER_TEST(InputDecode, GlfwKeys)
{
    // Letters, the digit row (HID: 1..9 then 0), F-keys, keypad digits.
    EMBER_CHECK(detail::glfw_key_to_key(65) == Key::A);
    EMBER_CHECK(detail::glfw_key_to_key(90) == Key::Z);
    EMBER_CHECK(detail::glfw_key_to_key(49) == Key::Digit1);
    EMBER_CHECK(detail::glfw_key_to_key(57) == Key::Digit9);
    EMBER_CHECK(detail::glfw_key_to_key(48) == Key::Digit0);
    EMBER_CHECK(detail::glfw_key_to_key(290) == Key::F1);
    EMBER_CHECK(detail::glfw_key_to_key(301) == Key::F12);
    EMBER_CHECK(detail::glfw_key_to_key(321) == Key::Keypad1);
    EMBER_CHECK(detail::glfw_key_to_key(320) == Key::Keypad0);

    // The rest by table.
    EMBER_CHECK(detail::glfw_key_to_key(256) == Key::Escape);
    EMBER_CHECK(detail::glfw_key_to_key(257) == Key::Enter);
    EMBER_CHECK(detail::glfw_key_to_key(32) == Key::Space);
    EMBER_CHECK(detail::glfw_key_to_key(265) == Key::Up);
    EMBER_CHECK(detail::glfw_key_to_key(340) == Key::LeftShift);
    EMBER_CHECK(detail::glfw_key_to_key(346) == Key::RightAlt);
    EMBER_CHECK(detail::glfw_key_to_key(96) == Key::Grave);

    // Keys with no HID usage here, and glfw's unknown key.
    EMBER_CHECK(detail::glfw_key_to_key(-1) == Key::None);
    EMBER_CHECK(detail::glfw_key_to_key(302) == Key::None); // F13
    EMBER_CHECK(detail::glfw_key_to_key(162) == Key::None); // WORLD_2
}

EMBER_TEST(InputDecode, Names)
{
    EMBER_CHECK(std::strcmp(key_name(Key::A), "A") == 0);
    EMBER_CHECK(std::strcmp(key_name(Key::Digit0), "0") == 0);
    EMBER_CHECK(std::strcmp(key_name(Key::Digit5), "5") == 0);
    EMBER_CHECK(std::strcmp(key_name(Key::F10), "F10") == 0);
    EMBER_CHECK(std::strcmp(key_name(Key::Keypad0), "Keypad 0") == 0);
    EMBER_CHECK(std::strcmp(key_name(Key::LeftShift), "Left Shift") == 0);
    EMBER_CHECK(std::strcmp(key_name(static_cast<Key>(0x87)), "Key 0x87") == 0);

    EMBER_CHECK(std::strcmp(pad_button_name(PadButton::Cross), "Cross") == 0);
    EMBER_CHECK(std::strcmp(pad_button_name(PadButton::Select), "Select") == 0);
    EMBER_CHECK(std::strcmp(pad_button_name(PadButton::Count), "?") == 0);
}

EMBER_TEST(InputDecode, KeyboardWithoutInitIsQuiet)
{
    // A Keyboard and Pads that were never started report nothing and touch no driver.
    Keyboard keyboard;
    keyboard.update(false);
    EMBER_CHECK(keyboard.events().empty());
    EMBER_CHECK(!keyboard.is_held(Key::A));

    Pads pads;
    pads.update();
    EMBER_CHECK(!pads.is_connected(PadPort::Port0));
    EMBER_CHECK(!pads.is_connected(PadPort::Port1));
    pads.set_rumble(PadPort::Port0, true, 0xFF);

    pads.set_invert_y(true);
    EMBER_CHECK(pads.invert_y());
}
