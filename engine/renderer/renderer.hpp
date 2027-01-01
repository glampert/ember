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
#include "ember/engine/renderer/font.hpp"
#include "ember/engine/renderer/frame_stats.hpp"
#include "ember/engine/renderer/image.hpp"
#include "ember/engine/renderer/types.hpp"

#include <span>

namespace ember::renderer
{

// The renderer's records behind TextureId and PaletteId: what a handle names.
struct TextureRecord
{
    TextureDesc desc; // a cooked texture's has no pixels
    u8 levels = 1;    // mip levels: one for every runtime texture
    bool cooked = false;
};

struct PaletteRecord
{
};

struct StaticMeshRecord
{
    u32 vertex_count = 0;
    u32 index_count = 0;
    f32 uv_density = 0.0f; // UV units a model unit (texture_lod.hpp), for its draws' mip levels
};

struct DisplacedSurfaceRecord
{
    DisplacedSurfaceDesc desc;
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

    // Text in `font` (Renderer::create_font), its top-left corner at `position`, each glyph a
    // sprite `scale` times its cell; printf-style, up to 511 characters. '\n' starts a line, a
    // character the font lacks draws as '?', `color` modulates the glyphs (their shadow stays
    // black). Returns where the pen ends.
    Vec2 text(FontId font, Vec2 position, Color color, u32 scale, const char* format, ...) EMBER_PRINTF_FMT(6, 7);

    // The width and height `text` would cover: the longest line, and the lines.
    Vec2 text_size(FontId font, u32 scale, const char* text) const;

    // Called by the renderer: the fonts text() can name.
    void set_font(FontId font, TextureId texture, PaletteId palette, const FontImage* image);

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

    struct Font
    {
        TextureId texture;
        PaletteId palette;
        const FontImage* image = nullptr;
    };
    Font m_fonts[kMaxFonts] = {};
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

    // A cooked texture with its mips (renderer::TextureAsset's loader makes them). Its memory is
    // borrowed until destroy_texture returns, as a TextureDesc's pixels are. Outside a frame.
    TextureId create_cooked_texture(const CookedTextureDesc& desc);

    // New pixels for a texture, of its format and size (16-byte aligned, borrowed as create_texture's
    // are), outside a frame: the next frame draws them. False (logged) when they do not fit it, or
    // the texture is a cooked one. On
    // return the old pixels are the caller's again (the PS2 waits for a chain still uploading from
    // them, as destroy_texture does).
    bool update_texture(TextureId texture, std::span<const u8> pixels);

    // Outside a frame. On return the texture's pixels are the caller's again (the PS2 waits for a
    // chain still uploading from them).
    void destroy_texture(TextureId texture);
    bool texture_valid(TextureId texture) const { return m_textures.contains(texture); }

    // A palette's 256 colours, in the GS scale (PaletteColor). Updates may come at any time, in or
    // out of a frame: the next frame drawn uses them.
    PaletteId create_palette();
    PaletteId create_palette(std::span<const PaletteColor, kPaletteColors> colors);
    // A palette from a cooked CLUT (an .etex's): 256 PSMCT32 words (R, G, B, A in bytes, GS alpha)
    // in CSM1 order, as the GS reads them. The PS2 copies them into the slot as they are.
    PaletteId create_cooked_palette(std::span<const u32, kPaletteColors> clut);
    void update_palette(PaletteId palette, std::span<const PaletteColor, kPaletteColors> colors);
    void destroy_palette(PaletteId palette);
    bool palette_valid(PaletteId palette) const { return m_palettes.contains(palette); }

    // ---- Fonts ----

    // A baked font (renderer/font.hpp) as a texture and a palette Canvas::text draws with; the
    // image is borrowed, as a texture's pixels are. Outside a frame.
    FontId create_font(const FontImage& image);
    void destroy_font(FontId font);
    bool font_valid(FontId font) const { return font.is_valid() && m_font_live[font.index]; }

    // The engine's own font (Terminus 16 Bold with a shadow), made at init: for overlays and
    // debug text in any game.
    FontId debug_font() const { return m_debug_font; }

    // ---- 3D: static meshes (rendering.md §2.1) ----

    // A static mesh, copied into the backend's form (the PS2's VU1 batches, the PC's buffers).
    // Invalid (logged) when the description is not a triangle list, an index is out of range, or
    // the meshes are all taken. Outside a frame.
    StaticMeshId create_static_mesh(const StaticMeshDesc& desc);
    void destroy_static_mesh(StaticMeshId mesh); // outside a frame
    bool static_mesh_valid(StaticMeshId mesh) const { return m_static_meshes.contains(mesh); }

    // Draws a static mesh in the frame (3D draws go before the canvas, in call order). A pass whose
    // texture is gone, or indexed without a live palette, draws the lit colour. Up to
    // kMaxMeshDraws a frame; past that, dropped with one warning a frame.
    void draw_static_mesh(StaticMeshId mesh, const Mat4& transform, const Material& material);

    // ---- 3D: displaced surfaces (rendering.md §2.6) ----

    // A displaced surface: a baked DisplacementImage (borrowed until destroy_displaced_surface
    // returns) over a flat square in model space. Invalid (logged) when the image is missing or
    // malformed, the extent is not positive, or the surfaces are all taken. Outside a frame.
    DisplacedSurfaceId create_displaced_surface(const DisplacedSurfaceDesc& desc);
    void destroy_displaced_surface(DisplacedSurfaceId surface); // outside a frame
    bool displaced_surface_valid(DisplacedSurfaceId surface) const { return m_displaced_surfaces.contains(surface); }

    // Draws a displaced surface in the frame, with the 3D draws in call order: its points moved out
    // by `displacement.height` at `displacement.quads` quads a patch side (1, 2, 4 or 8), lit per
    // point as a static mesh's vertices are, the material's passes as a static mesh's (wire: the
    // first pass's strips as lines). Shares draw_static_mesh's kMaxMeshDraws.
    void draw_displaced_surface(DisplacedSurfaceId surface, const Mat4& transform, const Material& material,
                                const Displacement& displacement);

    // ---- Camera/lighting ----

    // The camera and lights the frame's draws use; both keep their values across frames.
    void set_camera(const Camera& camera);
    void set_lights(const Lights& lights) { m_lights = lights; }

    // ---- State acessors ----

    // The frame rate and times over the last FrameClock::kWindow frames (frame_stats.hpp), in
    // every build.
    const FrameStats& stats() const { return m_stats; }

    // The mode's texture VRAM and the last frame's texture uploads and evictions (PS2; empty on PC).
    TextureStats texture_stats() const { return m_backend.texture_stats(); }

    // The picture's width over its height as the viewer sees it: 4:3 in the PS2's SD modes (a TV,
    // whatever the mode's lines), the drawing size's in its HD modes and on the PC (square pixels).
    f32 display_aspect() const;

    // The drawing size: the canvas's coordinate space (PS2: 640 by the mode's lines).
    u16 width() const { return m_backend.width(); }
    u16 height() const { return m_backend.height(); }

private:
    // The canvas's sprites with their handles resolved, for the backend.
    void resolve_sprites();

    // A 3D draw with its material's handles resolved (`uv_density`: the mesh's, for its passes'
    // mip levels); false when the frame's draws are full.
    bool add_draw(MeshKind kind, u32 mesh, f32 uv_density, const Mat4& transform, const Material& material,
                  const Displacement& displacement);

    Backend m_backend;
    Canvas m_canvas;
    FixedArray<DrawSprite, kMaxCanvasSprites> m_draw_sprites;

    Pool<TextureRecord> m_textures;
    Pool<PaletteRecord> m_palettes;
    Pool<StaticMeshRecord> m_static_meshes;
    Pool<DisplacedSurfaceRecord> m_displaced_surfaces;

    Camera m_camera;
    Lights m_lights;
    FixedArray<DrawMesh, kMaxMeshDraws> m_draws;
    bool m_draws_overflowed = false;

    bool m_font_live[kMaxFonts] = {};
    TextureId m_font_textures[kMaxFonts] = {};
    PaletteId m_font_palettes[kMaxFonts] = {};
    FontId m_debug_font;

    Config m_config;
    DisplayConfig m_display;
    Image* m_capture = nullptr;
    Color m_clear_color = Color::opaque(0, 0, 0);
    sys::Window* m_window = nullptr;

    u64 m_init_time = 0;
    u64 m_last_present = 0; // when the previous end_frame returned; 0 before the first
    FrameClock m_clock;
    FrameStats m_stats;

    bool m_initialized = false;
    bool m_in_frame = false;
};

// One line of `stats` at `at` in `font` (Renderer::debug_font), on a dark translucent band:
// "60.0 FPS  16.7 MS  MAX 17.1  WORK 3.2 MS". The game loop draws it with --stats
// (game::Config::show_stats).
void draw_stats(Canvas& canvas, FontId font, const FrameStats& stats, Vec2 at);

} // namespace ember::renderer
