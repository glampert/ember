// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: window.cpp
// Brief: sys::Window on PC: a fixed-size glfw window with no client API (the renderer draws
//        through Vulkan). Closing it or pressing Esc requests the game to quit.
// ================================================================================================

#include "ember/engine/sys/window.hpp"

#include "ember/engine/log.hpp"
#include "ember/engine/pc/gfx/vk/vulkan_loader.hpp"

#include <volk.h>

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

void on_glfw_key(GLFWwindow* window, int key, int /*scancode*/, int action, int /*mods*/)
{
    if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS)
    {
        glfwSetWindowShouldClose(window, GLFW_TRUE);
    }
}

} // namespace

Window::~Window()
{
    shutdown();
}

bool Window::init(const WindowConfig& config)
{
    glfwSetErrorCallback(&on_glfw_error);

    // glfw looks for the Vulkan loader by bare name only, which misses Homebrew's on macOS; give
    // it the one volk found. Must happen before glfwInit.
    if (gfx::vk::load_vulkan_loader())
    {
        glfwInitVulkanLoader(vkGetInstanceProcAddr);
    }

    if (glfwInit() != GLFW_TRUE)
    {
        log::error(log::Channel::Sys, "glfwInit failed");
        return false;
    }

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);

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
    glfwPollEvents();

    if (glfwWindowShouldClose(m_window) == GLFW_TRUE)
    {
        m_close_requested = true;
    }
}

} // namespace ember::sys
