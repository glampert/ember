// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: window.cpp
// Brief: sys::Window on PS2: the GS is the display, so there is nothing to open, poll or close.
//        The renderer backend sets up the GS itself.
// ================================================================================================

#include "ember/engine/sys/window.hpp"

namespace ember::sys
{

Window::~Window()
{
    shutdown();
}

bool Window::init(const WindowConfig& config)
{
    m_width = config.width;
    m_height = config.height;
    m_close_requested = false;
    return true;
}

void Window::shutdown() {}
void Window::poll_events() {}

} // namespace ember::sys
