// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: renderer.hpp
// Brief: The platform-independent renderer API, in its first, minimal form: a clear colour and
//        2D triangles on a Canvas. It is the start of the API in docs/architecture/rendering.md
//        §2.1 (same names); views, models, lights and textures arrive with milestones M3 to M5.
//
//   renderer.begin_frame();
//   renderer.set_clear_color(Color::opaque(32, 32, 64));
//   renderer.canvas().triangles(vertices);
//   renderer.end_frame(); // draws and presents
// ================================================================================================
#pragma once

#include "ember/engine/containers/array.hpp"
#include "ember/engine/renderer/backend.hpp"
#include "ember/engine/renderer/types.hpp"

#include <span>

namespace ember::renderer
{

// 2D drawing in pixels. Records into fixed storage until the frame ends.
class Canvas final
{
public:
    Canvas() = default;
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    // Adds a triangle list (vertices.size() must be a multiple of 3). Triangles past the frame's
    // capacity (kMaxCanvasVertices) are dropped with one warning per frame.
    void triangles(std::span<const CanvasVertex> vertices);

    std::span<const CanvasVertex> vertices() const { return m_vertices; }
    bool overflowed() const { return m_overflowed; }

    // Called by the renderer at the start of each frame.
    void reset();

private:
    FixedArray<CanvasVertex, kMaxCanvasVertices> m_vertices;
    bool m_overflowed = false;
};

class Renderer final
{
public:
    Renderer() = default;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool init(const Config& config, sys::Window& window);
    void shutdown();

    void begin_frame();
    void end_frame();

    void set_clear_color(Color color) { m_clear_color = color; }
    Canvas& canvas() { return m_canvas; }

    u16 width() const { return m_config.width; }
    u16 height() const { return m_config.height; }

private:
    Backend m_backend;
    Canvas m_canvas;
    Config m_config;
    Color m_clear_color = Color::opaque(0, 0, 0);
    bool m_initialized = false;
    bool m_in_frame = false;
};

} // namespace ember::renderer
