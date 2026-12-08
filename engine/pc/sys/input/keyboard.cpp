// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: keyboard.cpp
// Brief: The keyboard on PC (engine/sys/input/keyboard.hpp): the window's glfw keys, mapped to USB
//        HID usages (decode.hpp), queued as they arrive in glfwPollEvents and handed out by the
//        next update. Repeats are not keys (as raw mode on the PS2).
// ================================================================================================

#include "ember/engine/sys/input/keyboard.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/pc/sys/window_keys.hpp"
#include "ember/engine/sys/input/decode.hpp"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

namespace ember::sys::input
{
namespace
{

static_assert(GLFW_KEY_A == 65 && GLFW_KEY_0 == 48 && GLFW_KEY_F1 == 290 && GLFW_KEY_KP_0 == 320);
static_assert(GLFW_KEY_ESCAPE == 256 && GLFW_KEY_LEFT_SHIFT == 340 && GLFW_KEY_MENU == 348);

constexpr u32 kMaxPending = 64;

static KeyEvent s_pending[kMaxPending];
static u32 s_pending_count = 0;
static bool s_in_use = false;

void on_key(void*, int glfw_key, bool down)
{
    const Key key = detail::glfw_key_to_key(glfw_key);
    if (key != Key::None && s_pending_count < kMaxPending)
    {
        s_pending[s_pending_count++] = KeyEvent{ key, down };
    }
}

} // namespace

EMBER_COLD_FN bool Keyboard::init()
{
    EMBER_VERIFY_MSG(!m_initialized && !s_in_use, "one Keyboard at a time");

    m_event_count = 0;
    for (u32& word : m_held)
    {
        word = 0;
    }

    s_pending_count = 0;
    sys::detail::set_key_listener(&on_key, nullptr);
    s_in_use = true;
    m_initialized = true;
    log::info(log::Channel::Input, "keyboard: the window's keys");
    return true;
}

EMBER_COLD_FN void Keyboard::shutdown()
{
    if (!m_initialized)
    {
        return;
    }

    sys::detail::set_key_listener(nullptr, nullptr);
    s_pending_count = 0;
    m_event_count = 0;
    for (u32& word : m_held)
    {
        word = 0;
    }
    s_in_use = false;
    m_initialized = false;
}

void Keyboard::update(bool)
{
    m_event_count = 0;
    if (!m_initialized)
    {
        return;
    }

    for (u32 i = 0; i < s_pending_count; ++i)
    {
        push(s_pending[i].key, s_pending[i].down);
    }
    s_pending_count = 0;
    m_last_poll = 0;
    m_last_key = 0;
}

} // namespace ember::sys::input
