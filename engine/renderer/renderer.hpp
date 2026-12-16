// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: renderer.hpp
// Brief: The platform-independent renderer API, in its first form: a clear colour, and 2D on a
//        Canvas (triangles, sprites, rects) with textures and palettes. It is the start of the API
//        in docs/architecture/rendering.md §2.1 (same names); views, models and lights arrive with
//        R3 and later milestones.
//
//   const TextureId tex = renderer.create_texture({ TextureFormat::Indexed8, 128, 128, pixels });
//   const PaletteId pal = renderer.create_palette(colors);
//   renderer.begin_frame();
//   renderer.set_clear_color(Color::opaque(32, 32, 64));
//   renderer.canvas().triangles(vertices);
//   renderer.canvas().sprite({ .texture = tex, .palette = pal, .dst = { 10, 10, 128, 128 },
//                              .uv = { 0, 0, 128, 128 } });
//   renderer.end_frame(); // draws and presents
//
// The display mode is the Config's, changed between frames with set_display(); request_capture()
// copies the next frame's pixels (renderer/image.hpp writes them as PNG).
// ================================================================================================
#pragma once

#include "ember/engine/containers/array.hpp"
#include "ember/engine/renderer/backend.hpp"
#include "ember/engine/renderer/image.hpp"
#include "ember/engine/renderer/types.hpp"

#include <span>

namespace ember::renderer
{

// The renderer's records behind TextureId and PaletteId: what a handle names.
struct TextureRecord
{
    TextureDesc desc;
};

struct PaletteRecord
{
};

// 2D drawing in pixels, in the order it is recorded. Records into fixed storage until the frame
// ends; past a capacity (kMaxCanvasVertices, kMaxCanvasSprites, kMaxCanvasCommands) drawing is
// dropped with one warning per frame.
class Canvas final
{
public:
    Canvas() = default;
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    // Adds a triangle list (vertices.size() must be a multiple of 3).
    void triangles(std::span<const CanvasVertex> vertices);

    // A textured rectangle (renderer/types.hpp's Sprite), or an untextured one: rect().
    void sprite(const Sprite& sprite);
    void rect(const Rect& dst, Color color);

    std::span<const CanvasVertex> vertices() const { return m_vertices; }
    std::span<const Sprite> sprites() const { return m_sprites; }
    std::span<const CanvasCommand> commands() const { return m_commands; }
    bool overflowed() const { return m_overflowed; }

    // Called by the renderer at the start of each frame.
    void reset();

private:
    // Extends the last command when it is of `type`, else starts one; false when full.
    bool add_command(CanvasCommandType type, u32 first, u32 count);
    void overflow(const char* what);

    FixedArray<CanvasVertex, kMaxCanvasVertices> m_vertices;
    FixedArray<Sprite, kMaxCanvasSprites> m_sprites;
    FixedArray<CanvasCommand, kMaxCanvasCommands> m_commands;
    bool m_overflowed = false;
};

class Renderer final
{
public:
    Renderer() = default;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    // The display comes up in config.display's mode showing the splash (config.splash, or Ember's
    // logo), which stays until the first end_frame. PC: an uninitialized window runs headless.
    bool init(const Config& config, sys::Window& window);
    void shutdown();

    // Sleeps until the splash has been up `min_ms` since init (a game's minimum hold); at once when
    // it has been longer. The window's events run meanwhile (a macOS window shows its contents only
    // while they do), and closing it ends the hold.
    void hold_splash(u32 min_ms);

    // Switches the display mode at the next begin_frame (callable inside a frame). False, keeping
    // the current mode, when the platform cannot run it (PS2: a depth format of the wrong group,
    // 480p in FIELD mode; the PC draws any mode, at the size display.pc_resolution gives).
    bool set_display(const DisplayConfig& display);
    const DisplayConfig& display() const { return m_display; }

    void begin_frame();
    void end_frame();

    // The next end_frame also copies the frame into `out` (RGB8; out.valid() is false if the copy
    // failed). `out` must outlive that end_frame.
    void request_capture(Image& out) { m_capture = &out; }

    // What is on screen now, outside a frame (the splash before the first frame).
    bool capture_displayed(Image& out);

    void set_clear_color(Color color) { m_clear_color = color; }
    Canvas& canvas() { return m_canvas; }

    // ---- Textures and palettes ----

    // An invalid handle when the description is not drawable or the textures are all taken
    // (logged). Outside begin_frame/end_frame: the next frame can draw it.
    TextureId create_texture(const TextureDesc& desc);
    // Outside a frame. On return the texture's pixels are the caller's again (the PS2 waits for a
    // chain still uploading from them).
    void destroy_texture(TextureId texture);
    bool texture_valid(TextureId texture) const { return m_textures.contains(texture); }

    // A palette's 256 colours, in the GS scale (PaletteColor). Updates may come at any time, in or
    // out of a frame: the next frame drawn uses them.
    PaletteId create_palette();
    PaletteId create_palette(std::span<const PaletteColor, kPaletteColors> colors);
    void update_palette(PaletteId palette, std::span<const PaletteColor, kPaletteColors> colors);
    void destroy_palette(PaletteId palette);

    // The drawing size: the canvas's coordinate space (PS2: 640 by the mode's lines).
    u16 width() const { return m_backend.width(); }
    u16 height() const { return m_backend.height(); }

private:
    // The canvas's sprites with their handles resolved, for the backend.
    void resolve_sprites();

    Backend m_backend;
    Canvas m_canvas;
    Pool<TextureRecord> m_textures;
    Pool<PaletteRecord> m_palettes;
    FixedArray<DrawSprite, kMaxCanvasSprites> m_draw_sprites;
    Config m_config;
    DisplayConfig m_display;
    Image* m_capture = nullptr;
    Color m_clear_color = Color::opaque(0, 0, 0);
    sys::Window* m_window = nullptr;
    u64 m_init_time = 0;
    bool m_initialized = false;
    bool m_in_frame = false;
};

} // namespace ember::renderer
