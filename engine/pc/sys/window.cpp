// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: window.cpp
// Brief: sys::Window on PC: a fixed-size glfw window with no client API (the renderer creates
//        its own surface in engine/pc/gfx/<api>/). Closing it or pressing Esc requests the game
//        to quit.
// ================================================================================================

#include "ember/engine/sys/window.hpp"

#include "ember/engine/log.hpp"
#include "ember/engine/pc/sys/window_keys.hpp"

#if EMBER_PC_RENDERER_VK
    #include "ember/engine/pc/gfx/vk/vulkan_loader.hpp"
#endif // EMBER_PC_RENDERER_VK

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

namespace ember::sys
{
namespace
{

void on_glfw_error(int code, const char* description)
{
    log::error(log::Channel::Sys, "glfw error %d: %s", code, description);
}

static detail::KeyListener s_key_listener = nullptr;
static void* s_key_listener_user = nullptr;

void on_glfw_key(GLFWwindow* window, int key, int /*scancode*/, int action, int /*mods*/)
{
    if (s_key_listener != nullptr && action != GLFW_REPEAT)
    {
        s_key_listener(s_key_listener_user, key, action == GLFW_PRESS);
    }

    if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS)
    {
        glfwSetWindowShouldClose(window, GLFW_TRUE);
    }
}

} // namespace

void detail::set_key_listener(KeyListener listener, void* user)
{
    s_key_listener = listener;
    s_key_listener_user = user;
}

Window::~Window()
{
    shutdown();
}

bool Window::init(const WindowConfig& config)
{
    glfwSetErrorCallback(&on_glfw_error);

    // The rendering API may need to set glfw up before glfwInit: Vulkan hands it the loader.
#if EMBER_PC_RENDERER_VK
    gfx::vk::prepare_glfw();
#endif // EMBER_PC_RENDERER_VK

    if (glfwInit() != GLFW_TRUE)
    {
        log::error(log::Channel::Sys, "glfwInit failed");
        return false;
    }

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    // Resizable: the renderer letterboxes its frame into whatever size the window has (D-57).
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);

    m_window = glfwCreateWindow(config.width, config.height, config.title, nullptr, nullptr);
    if (m_window == nullptr)
    {
        glfwTerminate();
        return false;
    }

    glfwSetKeyCallback(m_window, &on_glfw_key);

    m_width = config.width;
    m_height = config.height;
    m_close_requested = false;

    log::info(log::Channel::Sys, "Window open (%ux%u). Press Esc or close the window to quit.",
              static_cast<u32>(m_width), static_cast<u32>(m_height));
    return true;
}

void Window::shutdown()
{
    if (m_window == nullptr)
    {
        return;
    }

    glfwDestroyWindow(m_window);
    glfwTerminate();
    m_window = nullptr;
}

void Window::poll_events()
{
    if (m_window == nullptr)
    {
        return; // Never opened (a headless renderer's window).
    }

    glfwPollEvents();

    if (glfwWindowShouldClose(m_window) == GLFW_TRUE)
    {
        m_close_requested = true;
    }
}

} // namespace ember::sys
