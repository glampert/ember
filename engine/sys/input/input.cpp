// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: input.cpp
// Brief: The shared half of input (decode.hpp, names, Keyboard's event list).
//
// Facts from quake2-ps2 (src/ps2/input/pad.cpp, input.cpp, keyboard.cpp at 1c77d60): libpad's
// buttons are active low; a stick byte centres on 128; a 0.25 dead zone, rescaled; ps2kbd's raw
// codes are HID usages. The glfw numbers are glfw3.h's (checked against it by
// engine/pc/sys/input/pads.cpp and keyboard.cpp); this file does not include glfw.
// ================================================================================================

#include "ember/engine/sys/input/decode.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/containers/fixed_string.hpp"
#include "ember/engine/sys/input/keyboard.hpp"

namespace ember::sys::input
{
namespace
{

// libpad.h's PAD_* masks.
constexpr u16 kPs2Select = 0x0001;
constexpr u16 kPs2L3 = 0x0002;
constexpr u16 kPs2R3 = 0x0004;
constexpr u16 kPs2Start = 0x0008;
constexpr u16 kPs2Up = 0x0010;
constexpr u16 kPs2Right = 0x0020;
constexpr u16 kPs2Down = 0x0040;
constexpr u16 kPs2Left = 0x0080;
constexpr u16 kPs2L2 = 0x0100;
constexpr u16 kPs2R2 = 0x0200;
constexpr u16 kPs2L1 = 0x0400;
constexpr u16 kPs2R1 = 0x0800;
constexpr u16 kPs2Triangle = 0x1000;
constexpr u16 kPs2Circle = 0x2000;
constexpr u16 kPs2Cross = 0x4000;
constexpr u16 kPs2Square = 0x8000;

struct ButtonBit
{
    u16 raw;
    PadButton button;
};

constexpr ButtonBit kPs2Buttons[] = {
    { kPs2Up, PadButton::Up },         { kPs2Down, PadButton::Down },
    { kPs2Left, PadButton::Left },     { kPs2Right, PadButton::Right },
    { kPs2Cross, PadButton::Cross },   { kPs2Circle, PadButton::Circle },
    { kPs2Square, PadButton::Square }, { kPs2Triangle, PadButton::Triangle },
    { kPs2L1, PadButton::L1 },         { kPs2R1, PadButton::R1 },
    { kPs2L2, PadButton::L2 },         { kPs2R2, PadButton::R2 },
    { kPs2L3, PadButton::L3 },         { kPs2R3, PadButton::R3 },
    { kPs2Start, PadButton::Start },   { kPs2Select, PadButton::Select },
};
static_assert(array_length(kPs2Buttons) == kPadButtons);

// glfw3.h's GLFW_GAMEPAD_BUTTON_* order: A, B, X, Y, left bumper, right bumper, back, start,
// guide, left thumb, right thumb, D-pad up, right, down, left. The PlayStation names are glfw's
// own aliases (GLFW_GAMEPAD_BUTTON_CROSS is A).
constexpr PadButton kGlfwButtons[] = {
    PadButton::Cross,  PadButton::Circle, PadButton::Square, PadButton::Triangle, PadButton::L1,   PadButton::R1,
    PadButton::Select, PadButton::Start,  PadButton::Count, // guide: the OS's
    PadButton::L3,     PadButton::R3,     PadButton::Up,     PadButton::Right,    PadButton::Down, PadButton::Left,
};
static_assert(array_length(kGlfwButtons) == detail::kGlfwGamepadButtons);

constexpr u32 kGlfwLeftTrigger = 4;
constexpr u32 kGlfwRightTrigger = 5;

// glfw3.h's GLFW_KEY_* values for the keys that are not plain ASCII.
struct GlfwKey
{
    int glfw;
    Key key;
};

constexpr GlfwKey kGlfwKeys[] = {
    { 32, Key::Space },
    { 39, Key::Apostrophe },
    { 44, Key::Comma },
    { 45, Key::Minus },
    { 46, Key::Period },
    { 47, Key::Slash },
    { 59, Key::Semicolon },
    { 61, Key::Equal },
    { 91, Key::LeftBracket },
    { 92, Key::Backslash },
    { 93, Key::RightBracket },
    { 96, Key::Grave },
    { 161, Key::NonUsBackslash }, // GLFW_KEY_WORLD_1
    { 256, Key::Escape },
    { 257, Key::Enter },
    { 258, Key::Tab },
    { 259, Key::Backspace },
    { 260, Key::Insert },
    { 261, Key::Delete },
    { 262, Key::Right },
    { 263, Key::Left },
    { 264, Key::Down },
    { 265, Key::Up },
    { 266, Key::PageUp },
    { 267, Key::PageDown },
    { 268, Key::Home },
    { 269, Key::End },
    { 280, Key::CapsLock },
    { 281, Key::ScrollLock },
    { 282, Key::NumLock },
    { 283, Key::PrintScreen },
    { 284, Key::Pause },
    { 330, Key::KeypadPeriod },
    { 331, Key::KeypadDivide },
    { 332, Key::KeypadMultiply },
    { 333, Key::KeypadMinus },
    { 334, Key::KeypadPlus },
    { 335, Key::KeypadEnter },
    { 336, Key::KeypadEqual },
    { 340, Key::LeftShift },
    { 341, Key::LeftControl },
    { 342, Key::LeftAlt },
    { 343, Key::LeftGui },
    { 344, Key::RightShift },
    { 345, Key::RightControl },
    { 346, Key::RightAlt },
    { 347, Key::RightGui },
    { 348, Key::Menu },
};

constexpr int kGlfwKey0 = 48;
constexpr int kGlfwKey9 = 57;
constexpr int kGlfwKeyA = 65;
constexpr int kGlfwKeyZ = 90;
constexpr int kGlfwKeyF1 = 290;
constexpr int kGlfwKeyF12 = 301;
constexpr int kGlfwKeyKeypad0 = 320;
constexpr int kGlfwKeyKeypad9 = 329;

struct KeyName
{
    Key key;
    const char* name;
};

constexpr KeyName kKeyNames[] = {
    { Key::Enter, "Enter" },
    { Key::Escape, "Escape" },
    { Key::Backspace, "Backspace" },
    { Key::Tab, "Tab" },
    { Key::Space, "Space" },
    { Key::Minus, "-" },
    { Key::Equal, "=" },
    { Key::LeftBracket, "[" },
    { Key::RightBracket, "]" },
    { Key::Backslash, "\\" },
    { Key::NonUsHash, "Non-US #" },
    { Key::Semicolon, ";" },
    { Key::Apostrophe, "'" },
    { Key::Grave, "`" },
    { Key::Comma, "," },
    { Key::Period, "." },
    { Key::Slash, "/" },
    { Key::CapsLock, "Caps Lock" },
    { Key::PrintScreen, "Print Screen" },
    { Key::ScrollLock, "Scroll Lock" },
    { Key::Pause, "Pause" },
    { Key::Insert, "Insert" },
    { Key::Home, "Home" },
    { Key::PageUp, "Page Up" },
    { Key::Delete, "Delete" },
    { Key::End, "End" },
    { Key::PageDown, "Page Down" },
    { Key::Right, "Right" },
    { Key::Left, "Left" },
    { Key::Down, "Down" },
    { Key::Up, "Up" },
    { Key::NumLock, "Num Lock" },
    { Key::KeypadDivide, "Keypad /" },
    { Key::KeypadMultiply, "Keypad *" },
    { Key::KeypadMinus, "Keypad -" },
    { Key::KeypadPlus, "Keypad +" },
    { Key::KeypadEnter, "Keypad Enter" },
    { Key::KeypadPeriod, "Keypad ." },
    { Key::NonUsBackslash, "Non-US \\" },
    { Key::Menu, "Menu" },
    { Key::KeypadEqual, "Keypad =" },
    { Key::LeftControl, "Left Control" },
    { Key::LeftShift, "Left Shift" },
    { Key::LeftAlt, "Left Alt" },
    { Key::LeftGui, "Left GUI" },
    { Key::RightControl, "Right Control" },
    { Key::RightShift, "Right Shift" },
    { Key::RightAlt, "Right Alt" },
    { Key::RightGui, "Right GUI" },
};

constexpr const char* kButtonNames[] = { "Up", "Down", "Left", "Right", "Cross", "Circle", "Square", "Triangle",
                                         "L1", "R1",   "L2",   "R2",    "L3",    "R3",     "Start",  "Select" };
static_assert(array_length(kButtonNames) == kPadButtons);

bool in(u8 usage, Key first, Key last)
{
    return usage >= key_usage(first) && usage <= key_usage(last);
}

} // namespace

// ------------------------------------------------------------------------------------------------
// Names

EMBER_COLD_FN const char* pad_button_name(PadButton button)
{
    const u32 index = static_cast<u32>(button);
    return index < kPadButtons ? kButtonNames[index] : "?";
}

EMBER_COLD_FN const char* key_name(Key key)
{
    // Runs of letters, digits, F-keys and keypad digits are named by arithmetic.
    static FixedString<16> s_name;
    const u8 usage = key_usage(key);

    if (in(usage, Key::A, Key::Z))
    {
        s_name.format("%c", static_cast<char>('A' + (usage - key_usage(Key::A))));
        return s_name.c_str();
    }
    if (in(usage, Key::Digit1, Key::Digit0))
    {
        s_name.format(
            "%c", usage == key_usage(Key::Digit0) ? '0' : static_cast<char>('1' + (usage - key_usage(Key::Digit1))));
        return s_name.c_str();
    }
    if (in(usage, Key::F1, Key::F12))
    {
        s_name.format("F%u", static_cast<u32>(usage - key_usage(Key::F1)) + 1);
        return s_name.c_str();
    }
    if (in(usage, Key::Keypad1, Key::Keypad0))
    {
        s_name.format("Keypad %u",
                      usage == key_usage(Key::Keypad0) ? 0u : static_cast<u32>(usage - key_usage(Key::Keypad1)) + 1);
        return s_name.c_str();
    }

    for (const KeyName& entry : kKeyNames)
    {
        if (entry.key == key)
        {
            return entry.name;
        }
    }

    s_name.format("Key 0x%02X", static_cast<u32>(usage));
    return s_name.c_str();
}

// ------------------------------------------------------------------------------------------------
// Decoding

namespace detail
{

u32 decode_ps2_buttons(u16 raw)
{
    const u16 down = static_cast<u16>(raw ^ 0xFFFFu);
    u32 held = 0;
    for (const ButtonBit& entry : kPs2Buttons)
    {
        if ((down & entry.raw) != 0)
        {
            held |= pad_button_bit(entry.button);
        }
    }
    return held;
}

f32 apply_dead_zone(f32 value, f32 dead_zone)
{
    const f32 magnitude = value < 0.0f ? -value : value;
    if (magnitude <= dead_zone || dead_zone >= 1.0f)
    {
        return 0.0f;
    }

    const f32 scaled = (magnitude - dead_zone) / (1.0f - dead_zone);
    const f32 clamped = scaled > 1.0f ? 1.0f : scaled;
    return value < 0.0f ? -clamped : clamped;
}

f32 decode_ps2_axis(u8 raw, f32 dead_zone)
{
    f32 value = static_cast<f32>(static_cast<s32>(raw) - 128) / 127.0f;
    value = value < -1.0f ? -1.0f : value;
    return apply_dead_zone(value, dead_zone);
}

void set_sticks(PadState& state, f32 left_x, f32 left_y, f32 right_x, f32 right_y, const PadsConfig& config)
{
    const f32 y_sign = config.invert_y ? -1.0f : 1.0f;
    state.left_x = apply_dead_zone(left_x, config.dead_zone);
    state.left_y = y_sign * apply_dead_zone(left_y, config.dead_zone);
    state.right_x = apply_dead_zone(right_x, config.dead_zone);
    state.right_y = y_sign * apply_dead_zone(right_y, config.dead_zone);
}

void apply_buttons(PadState& state, u32 held)
{
    state.pressed = held & ~state.held;
    state.released = state.held & ~held;
    state.held = held;
}

void release_all(PadState& state)
{
    apply_buttons(state, 0);
    state.left_x = 0.0f;
    state.left_y = 0.0f;
    state.right_x = 0.0f;
    state.right_y = 0.0f;
}

u32 decode_glfw_buttons(const u8 (&buttons)[kGlfwGamepadButtons], const f32 (&axes)[kGlfwGamepadAxes])
{
    u32 held = 0;
    for (u32 i = 0; i < kGlfwGamepadButtons; ++i)
    {
        if (buttons[i] != 0 && kGlfwButtons[i] != PadButton::Count)
        {
            held |= pad_button_bit(kGlfwButtons[i]);
        }
    }

    // Triggers rest at -1 and reach 1: past halfway is 0.
    if (axes[kGlfwLeftTrigger] > 0.0f)
    {
        held |= pad_button_bit(PadButton::L2);
    }
    if (axes[kGlfwRightTrigger] > 0.0f)
    {
        held |= pad_button_bit(PadButton::R2);
    }
    return held;
}

Key glfw_key_to_key(int glfw_key)
{
    if (glfw_key >= kGlfwKeyA && glfw_key <= kGlfwKeyZ)
    {
        return static_cast<Key>(key_usage(Key::A) + (glfw_key - kGlfwKeyA));
    }
    if (glfw_key >= kGlfwKey0 && glfw_key <= kGlfwKey9)
    {
        // HID runs 1..9, then 0.
        return glfw_key == kGlfwKey0 ? Key::Digit0
                                     : static_cast<Key>(key_usage(Key::Digit1) + (glfw_key - kGlfwKey0 - 1));
    }
    if (glfw_key >= kGlfwKeyF1 && glfw_key <= kGlfwKeyF12)
    {
        return static_cast<Key>(key_usage(Key::F1) + (glfw_key - kGlfwKeyF1));
    }
    if (glfw_key >= kGlfwKeyKeypad0 && glfw_key <= kGlfwKeyKeypad9)
    {
        return glfw_key == kGlfwKeyKeypad0
                   ? Key::Keypad0
                   : static_cast<Key>(key_usage(Key::Keypad1) + (glfw_key - kGlfwKeyKeypad0 - 1));
    }

    for (const GlfwKey& entry : kGlfwKeys)
    {
        if (entry.glfw == glfw_key)
        {
            return entry.key;
        }
    }
    return Key::None;
}

} // namespace detail

// ------------------------------------------------------------------------------------------------
// Keyboard: the shared half

void Keyboard::push(Key key, bool down)
{
    const u8 usage = key_usage(key);
    const u32 bit = 1u << (usage % 32);
    u32& word = m_held[usage / 32];

    // A down for a held key or an up for a free one changes nothing (a missed event, or two
    // keyboards): only real changes are events.
    if (down == ((word & bit) != 0))
    {
        return;
    }

    word = down ? (word | bit) : (word & ~bit);
    if (m_event_count < kMaxKeyEvents)
    {
        m_events[m_event_count++] = KeyEvent{ key, down };
    }
}

void Keyboard::replace_events(std::span<const KeyEvent> events)
{
    m_event_count = 0;
    for (const KeyEvent& event : events)
    {
        push(event.key, event.down);
    }
}

PadSnapshot Pads::snapshot(PadPort port) const
{
    const PadState& state = m_states[pad_index(port)];
    PadSnapshot out;
    out.connected = state.connected;
    out.analog = state.analog;
    out.rumble = state.rumble;
    out.held = state.held;
    out.left_x = state.left_x;
    out.left_y = state.left_y;
    out.right_x = state.right_x;
    out.right_y = state.right_y;
    return out;
}

void Pads::replace_state(PadPort port, const PadSnapshot& snapshot)
{
    PadState& state = m_states[pad_index(port)];
    state.connected = snapshot.connected;
    state.analog = snapshot.analog;
    state.rumble = snapshot.rumble;
    detail::apply_buttons(state, snapshot.held);
    state.left_x = snapshot.left_x;
    state.left_y = snapshot.left_y;
    state.right_x = snapshot.right_x;
    state.right_y = snapshot.right_y;
}

bool Keyboard::was_pressed(Key key) const
{
    for (u32 i = 0; i < m_event_count; ++i)
    {
        if (m_events[i].key == key && m_events[i].down)
        {
            return true;
        }
    }
    return false;
}

} // namespace ember::sys::input
