// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: window_keys.hpp
// Brief: The PC window's keys for the input module (engine/pc/sys/input/keyboard.cpp): one
//        listener the window's glfw key callback forwards presses and releases to (not repeats).
//        A null listener until a Keyboard sets one, so games without a keyboard link none of it.
//        PC-only; main thread (glfw delivers keys in glfwPollEvents).
// ================================================================================================
#pragma once

namespace ember::sys::detail
{

using KeyListener = void (*)(void* user, int glfw_key, bool down);

void set_key_listener(KeyListener listener, void* user); // null stops

} // namespace ember::sys::detail
