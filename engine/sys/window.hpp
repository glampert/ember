// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: window.hpp
// Brief: The display window. On PC it is a glfw window (no client API: the renderer draws through
//        the PC rendering API, Vulkan). On PS2 the GS is the display, so the window only
//        remembers its size and never asks to close.
//
// One declaration, one definition per platform (engine/ps2/sys/window.cpp,
// engine/pc/sys/window.cpp): same class and member names everywhere.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

#if EMBER_PLATFORM_PC
struct GLFWwindow;
#endif // EMBER_PLATFORM_PC

namespace ember::sys
{

struct WindowConfig
{
    const char* title = "Ember";
    u16 width = 640;
    u16 height = 448;
};

class Window final
{
public:
    Window() = default;
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    ~Window();

    bool init(const WindowConfig& config);
    void shutdown();

    // Processes pending window events. On PC, closing the window or pressing Esc sets
    // close_requested().
    void poll_events();
    bool close_requested() const { return m_close_requested; }

    u16 width() const { return m_width; }
    u16 height() const { return m_height; }

#if EMBER_PLATFORM_PC
    GLFWwindow* native() const { return m_window; }
#endif // EMBER_PLATFORM_PC

private:
    u16 m_width = 0;
    u16 m_height = 0;
    bool m_close_requested = false;

#if EMBER_PLATFORM_PC
    GLFWwindow* m_window = nullptr;
#endif // EMBER_PLATFORM_PC
};

} // namespace ember::sys
