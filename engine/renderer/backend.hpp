// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: backend.hpp
// Brief: The platform renderer backend: one declaration, one definition per platform
//        (engine/ps2/renderer/backend.cpp: packet2/graph/draw/dma and VU1;
//        engine/pc/renderer/vk/backend.cpp: Vulkan, D-45). Same class and members everywhere.
//
// The backends keep their state in their own .cpp, so neither the SDK headers nor Vulkan's leak
// into code that includes the renderer. There is one renderer per process.
// ================================================================================================
#pragma once

#include "ember/engine/renderer/types.hpp"

namespace ember::sys
{
class Window;
} // namespace ember::sys

namespace ember::renderer
{

class Backend final
{
public:
    Backend() = default;
    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;

    bool init(const Config& config, sys::Window& window);
    void shutdown();

    // Draws the frame and presents it: on PS2 it waits for the next vsync, on PC it presents
    // through a FIFO swapchain (which also paces to the display).
    void submit(const FrameData& frame);

private:
    bool m_initialized = false;
};

} // namespace ember::renderer
