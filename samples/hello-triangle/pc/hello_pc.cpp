// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: hello_pc.cpp
// Brief: PC half of hello-triangle: a glfw window that runs until closed (or Esc, or --frames N).
//        It creates no graphics context: the Vulkan backend arrives in milestone M3, so the
//        window shows only the system's default background for now.
// ================================================================================================

#include "hello.hpp"

#include "ember/engine/log.hpp"

#include <GLFW/glfw3.h>

namespace hello_triangle
{
namespace
{

void on_glfw_error(int code, const char* description)
{
    ember::log::error(ember::log::Channel::Sys, "glfw error %d: %s", code, description);
}

} // namespace

int run(ember::u32 max_frames)
{
    using namespace ember;

    glfwSetErrorCallback(&on_glfw_error);
    if (glfwInit() != GLFW_TRUE)
    {
        log::error(log::Channel::Sys, "glfwInit failed");
        return 1;
    }

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
    GLFWwindow* window = glfwCreateWindow(640, 448, "Ember: hello-triangle", nullptr, nullptr);
    if (window == nullptr)
    {
        glfwTerminate();
        return 1;
    }
    log::info(log::Channel::Sys, "Window open (640x448). Press Esc or close the window to quit.");

    u32 frame = 0;
    while (glfwWindowShouldClose(window) == GLFW_FALSE && (max_frames == 0 || frame < max_frames))
    {
        // glfw's API takes double; PC-only code. ember-lint: allow(double)
        glfwWaitEventsTimeout(1.0 / 60.0); // ember-lint: allow(double)
        if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS)
        {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
        }
        ++frame;
    }
    log::info(log::Channel::Game, "Ran %u frames", frame);

    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}

} // namespace hello_triangle
