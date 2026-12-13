// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: renderer.cpp
// Brief: The common renderer: records the frame (clear colour, canvas triangles) and hands it to
//        the platform backend at end_frame().
// ================================================================================================

#include "ember/engine/renderer/renderer.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/sys/window.hpp"
#include "ember/engine/time/time.hpp"

namespace ember::renderer
{

// ---- Canvas -----------------------------------------------------------------------------------

void Canvas::triangles(std::span<const CanvasVertex> vertices)
{
    EMBER_ASSERT_MSG(vertices.size() % 3 == 0, "invalid triangle list of %zu vertices", vertices.size());

    const u32 free_vertices = m_vertices.capacity() - m_vertices.size();
    u32 count = static_cast<u32>(vertices.size());

    if (count > free_vertices)
    {
        if (!m_overflowed)
        {
            log::warning(log::Channel::Renderer, "Canvas full (%u vertices): dropping triangles this frame",
                         kMaxCanvasVertices);
        }

        m_overflowed = true;
        count = free_vertices - (free_vertices % 3);
    }

    m_vertices.append(vertices.first(count));
}

void Canvas::reset()
{
    m_vertices.clear();
    m_overflowed = false;
}

// ---- Renderer ---------------------------------------------------------------------------------

bool Renderer::init(const Config& config, sys::Window& window)
{
    EMBER_VERIFY_MSG(!m_initialized, "renderer initialized twice");
    EMBER_VERIFY_MSG(config.width > 0 && config.height > 0, "invalid renderer size %ux%u",
                     static_cast<u32>(config.width), static_cast<u32>(config.height));

    m_config = config;
    m_display = config.display;
    if (!m_backend.init(config, window))
    {
        log::error(log::Channel::Renderer, "Renderer backend failed to initialize");
        return false;
    }

    m_window = &window;
    m_init_time = time::now();
    m_initialized = true;
    return true;
}

void Renderer::hold_splash(u32 min_ms)
{
    EMBER_ASSERT(m_initialized);

    // In 10 ms steps: no 64-bit division to turn the ticks left into microseconds.
    const u64 wanted = time::ms_to_ticks(min_ms);
    while (time::now() - m_init_time < wanted && !m_window->close_requested())
    {
        m_window->poll_events();
        sys::sleep_us(10'000);
    }
}

bool Renderer::set_display(const DisplayConfig& display)
{
    EMBER_ASSERT(m_initialized);

    if (!m_backend.set_display(display))
    {
        return false;
    }

    m_display = display;
    return true;
}

bool Renderer::capture_displayed(Image& out)
{
    EMBER_ASSERT(m_initialized && !m_in_frame);
    return m_backend.capture_displayed(out);
}

void Renderer::shutdown()
{
    if (!m_initialized)
    {
        return;
    }

    m_backend.shutdown();
    m_initialized = false;
}

void Renderer::begin_frame()
{
    EMBER_ASSERT(m_initialized && !m_in_frame);

    m_backend.begin_frame();
    m_canvas.reset();
    m_clear_color = Color::opaque(0, 0, 0);
    m_in_frame = true;
}

void Renderer::end_frame()
{
    EMBER_ASSERT(m_initialized && m_in_frame);

    const std::span<const CanvasVertex> vertices = m_canvas.vertices();

    FrameData frame;
    frame.clear_color = m_clear_color;
    frame.vertices = vertices.data();
    frame.vertex_count = static_cast<u32>(vertices.size());

    m_backend.submit(frame, m_capture);
    m_capture = nullptr;
    m_in_frame = false;
}

} // namespace ember::renderer
