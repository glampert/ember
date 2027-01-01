// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: types.hpp
// Brief: Renderer value types shared by the common renderer and the platform backends.
// ================================================================================================
#pragma once

#include "ember/engine/assets/formats/generated/texture.hpp"
#include "ember/engine/containers/array.hpp"
#include "ember/engine/containers/pool.hpp"
#include "ember/engine/math/types.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::renderer
{

// ---- Video modes and renderer configs  ---------------------------------------------------------

struct SplashImage;

// The display mode (rendering.md §1.1). The PS2 maps it to gfx::gs::DisplayMode; the PC shows a
// window of Config's size and ignores the rest.
enum class VideoStandard : u8
{
    Auto, // the console's own
    Ntsc,
    Pal,
};

enum class VideoOutput : u8
{
    Interlaced,     // 480i/576i
    Progressive480, // 480p (FRAME mode)
    Progressive720, // 720p: 1280x720, 16/16 without depth (FRAME mode, D-72)
    Interlaced1080, // 1080i: 1920x1024 in two 512-line fields, 16/16 without depth (FRAME mode)
};

enum class Interlace : u8
{
    Field, // a full-height buffer, flicker-filtered
    Frame, // a half-height buffer shown on both fields: the fill-rate fallback
};

enum class FrameFormat : u8
{
    Color16,          // 16/16: most texture VRAM, 1-bit alpha, dithered
    Color32Display16, // 32/16: 32-bit blending, a 16-bit display buffer
    Color32,          // 32/32: best quality
};

enum class DepthFormat : u8
{
    Depth16,
    Depth32, // 32-bit colour only
    None,    // no depth buffer: draws paint in the order they come (the HD modes' only choice)
};

// The PC's drawing size (D-57). The PC draws into a target of its own and scales it into the window
// (nearest, aspect kept). The PS2 ignores this.
enum class PcResolution : u8
{
    Console, // the PS2 canvas for the mode: 640x448 NTSC (and Auto), 640x512 PAL, 640x480 480p
    Window,  // the window's size in pixels, following resizes
    Fixed,   // pc_width x pc_height
};

struct DisplayConfig
{
    VideoOutput output = VideoOutput::Interlaced;
    VideoStandard standard = VideoStandard::Auto;
    Interlace interlace = Interlace::Field;
    FrameFormat frame_format = FrameFormat::Color32; // 32/32 with a 16-bit (PSMZ16S) depth buffer
    DepthFormat depth_format = DepthFormat::Depth16;

    PcResolution pc_resolution = PcResolution::Console;
    u16 pc_width = 0; // PcResolution::Fixed only
    u16 pc_height = 0;
};

// Whether the PC turns on Vulkan validation by default: in Debug builds (debug, asan, coverage),
// not in Profile or Release. The code is in every build; Config::gpu_validation picks.
constexpr bool kGpuValidationDefault = EMBER_BUILD_PROFILE == 0 && EMBER_BUILD_RELEASE == 0;

struct Config
{
    // The PC window's size in points. The drawing size comes from display (Renderer::width/height).
    u16 width = 640;
    u16 height = 448;

    DisplayConfig display;

    // The boot splash: shown by init until the first frame presents. nullptr is Ember's logo.
    const SplashImage* splash = nullptr;

    // PC: the Vulkan validation layer, when it is installed. The PS2 ignores it.
    bool gpu_validation = kGpuValidationDefault;

    // PS2: build frame N+1 while frame N draws (D-58); false waits for each frame's chain before
    // the next is built (--serial-frames), for profiling and debugging. The PC ignores it.
    bool pipelined_frames = true;

    // How many textures and palettes can exist at once (fixed at init). On the PS2 each palette
    // keeps a CLUT slot of 4 blocks at the top of texture VRAM.
    u16 max_textures = 128;
    u16 max_palettes = 32;
    u16 max_static_meshes = 64;
    u16 max_displaced_surfaces = 16;
};

// ---- 2D Canvas  --------------------------------------------------------------------------------

// A 2D vertex: position in pixels (origin at the top-left corner, y down) and a colour with
// alpha in the platform's native scale (Color::opaque / Color::translucent).
struct CanvasVertex
{
    Vec2 position;
    Color color;
};

static_assert(sizeof(CanvasVertex) == 12);

// Canvas capacity per frame: triangle vertices, sprites (rects included), and commands (each run of
// triangles or of sprites between the other kind).
constexpr u32 kMaxCanvasVertices = 3 * 256;
constexpr u32 kMaxCanvasSprites = 2048; // every glyph of Canvas::text is a sprite
constexpr u32 kMaxCanvasCommands = 256;

// A rectangle: position and size (canvas pixels, or texels for a sprite's uv).
struct Rect
{
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 width = 0.0f;
    f32 height = 0.0f;
};

// ---- Textures and palettes (rendering.md §2.1) -------------------------------------------------

enum class TextureFormat : u8
{
    Rgba32,   // 4 bytes a texel: R, G, B, A (A 0x80 = 1.0)
    Indexed8, // a byte a texel: an index into a Palette; at least 128 texels wide
    Indexed4, // two texels a byte, the first in the low nibble: an index into a Palette's first 16
              // colours; at least 128 texels wide
    Rgba5551, // a u16 a texel (little-endian): R in bits 0-4, G 5-9, B 10-14, A bit 15; each channel
              // reads as its 5 bits shifted up 3, A 1 as 0x80 (1.0) and 0 as 0 (the GS's TEXA)
};

constexpr bool is_indexed(TextureFormat format)
{
    return format == TextureFormat::Indexed8 || format == TextureFormat::Indexed4;
}

constexpr u32 texture_bits_per_texel(TextureFormat format)
{
    switch (format)
    {
    case TextureFormat::Rgba32: return 32;
    case TextureFormat::Indexed8: return 8;
    case TextureFormat::Indexed4: return 4;
    case TextureFormat::Rgba5551: return 16;
    }
    return 32;
}

// The most mip levels a texture has: the GS's MXL reaches 6.
constexpr u32 kMaxTextureLevels = 7;

enum class TextureFilter : u8
{
    Nearest,
    Bilinear, // an indexed texture filters after the palette lookup, as the GS does
};

enum class TextureAddress : u8
{
    Repeat,
    Clamp,
};

// Between a texture's mip levels, as the GS picks them per pixel (LOD = log2(w) + K, K per draw
// from the texels a pixel covers; renderer/texture_lod.hpp): None samples level 0 only; Nearest
// takes the level nearest the LOD; Linear blends the two around it. A texture of one level
// (every runtime texture) samples level 0 whatever the mip filter.
enum class MipFilter : u8
{
    None,
    Nearest,
    Linear,
};

// The mode's texture VRAM and the texture cache's work in the last frame drawn (PS2, D-61; the PC
// has no VRAM budget and leaves it empty).
struct TextureStats
{
    bool vram = false;   // a VRAM budget applies (PS2)
    u32 buffers_kib = 0; // the mode's colour and depth buffers
    u32 arena_kib = 0;   // what textures get (below the palettes' CLUT slots)
    u32 uploads = 0;     // the last frame's
    u32 upload_kib = 0;
    u32 evictions = 0; // mid-frame ones included
    u32 fallbacks = 0; // binds that found no room: drawn untextured
};

// A texture's pixels are borrowed: they stay alive and unchanged until destroy_texture returns
// (the PS2 uploads from them again whenever its texture cache brings the texture back). 16-byte
// aligned; width and height powers of two from 8 to 1024.
struct TextureDesc
{
    TextureFormat format = TextureFormat::Rgba32;
    u16 width = 0;
    u16 height = 0;
    std::span<const u8> pixels;
};

// A cooked texture (an .etex, assets/texture_file.hpp, D-69): its GS memory image of `blocks`
// blocks with every level in it, carried by `rects` (PSMCT32 rectangles of `upload`'s words).
// Borrowed as a TextureDesc's pixels are, and checked by the loader. Width and height powers of
// two from 8 to 1024, levels 1 to 7.
struct CookedTextureDesc
{
    TextureFormat format = TextureFormat::Rgba32;
    u16 width = 0;
    u16 height = 0;
    u32 blocks = 0;
    std::span<const assets::TextureLevel> levels;
    std::span<const assets::TextureRect> rects;
    std::span<const u8> upload; // 16-byte aligned, blocks * 256 bytes
};

// A palette entry or texel colour in the cooked format's scale on every platform (D-8, D-61):
// alpha 0x80 = 1.0, up to 0xFF (about 2.0), what the GS stores. Vertex colours (Color) stay native.
struct PaletteColor
{
    u8 r = 0;
    u8 g = 0;
    u8 b = 0;
    u8 a = 0;

    // From a native Color: the identity on PS2; the PC halves its alpha, rounding.
    static constexpr PaletteColor from_color(Color color)
    {
#if EMBER_PLATFORM_PS2
        return { color.r, color.g, color.b, color.a };
#else  // EMBER_PLATFORM_PS2
        return { color.r, color.g, color.b, static_cast<u8>((color.a * 128u + 127u) / 255u) };
#endif // EMBER_PLATFORM_PS2
    }

    // Back to a native Color, alpha above 1.0 clamped.
    constexpr Color to_color() const
    {
#if EMBER_PLATFORM_PS2
        return { r, g, b, a > 0x80 ? static_cast<u8>(0x80) : a };
#else  // EMBER_PLATFORM_PS2
        return { r, g, b, a >= 0x80 ? static_cast<u8>(0xFF) : static_cast<u8>((a * 255u + 64u) / 128u) };
#endif // EMBER_PLATFORM_PS2
    }
};

constexpr u32 kPaletteColors = 256;

struct TextureRecord;
struct PaletteRecord;
using TextureId = Handle<TextureRecord>;
using PaletteId = Handle<PaletteRecord>;

// ---- Fonts and Sprites  ------------------------------------------------------------------------

// A font Renderer::create_font made (a texture, a palette and the FontImage's metrics); a small
// index, valid until destroy_font.
struct FontId
{
    u8 index = 0xFF;
    constexpr bool is_valid() const { return index != 0xFF; }
};

constexpr u32 kMaxFonts = 8;

// A sprite on the Canvas: `uv` in texels of its texture (an Indexed8 one needs `palette`); `color`
// modulates the texels (native scale: Color::opaque is 1.0). An invalid texture draws a rect of
// `color`.
struct Sprite
{
    TextureId texture = {};
    PaletteId palette = {};
    Rect dst = {};
    Rect uv = {};
    Color color = Color::opaque(255, 255, 255);
    TextureFilter filter = TextureFilter::Nearest;
    TextureAddress address_u = TextureAddress::Clamp;
    TextureAddress address_v = TextureAddress::Clamp;
    MipFilter mip_filter = MipFilter::None; // a mipmapped texture: its level from uv / dst
};

// ---- 3D: static meshes, the camera, lights and materials (rendering.md §2.1) -------------------

// Static meshes are rigid and lit per vertex (VU1's StaticLit on the PS2). Skinned meshes come
// later with types, a program and a draw call of their own.

// A static mesh's vertex: model space, a unit normal, texture coordinates (0 to 1 across a
// texture; repeats beyond with TextureAddress::Repeat), and a colour that modulates the light
// (native scale: Color::opaque is 1.0).
struct StaticMeshVertex
{
    Vec3 position;
    Vec3 normal;
    Vec2 uv;
    Color color = Color::opaque(255, 255, 255);
};

// A surface's tangent space in model space, as a NormalGL normal map reads it: `tangent` along +u,
// `bitangent` up the image (towards -v), `normal` out of the surface. Unit and right-handed
// (tangent x bitangent = normal).
struct TangentFrame
{
    Vec3 tangent;
    Vec3 bitangent;
    Vec3 normal;
};

// A triangle list (counter-clockwise front faces, though nothing is culled yet). The data is copied
// into the backend's form by create_static_mesh, so it may go once that returns.
struct StaticMeshDesc
{
    std::span<const StaticMeshVertex> vertices;
    std::span<const u16> indices; // a multiple of 3
};

struct StaticMeshRecord;
using StaticMeshId = Handle<StaticMeshRecord>;

// ---- 3D: displaced surfaces (rendering.md §2.6) ------------------------------------------------

struct DisplacementImage; // renderer/displacement_image.hpp

// A flat square surface moved out along its normal by a baked height map (VU1's Displace on the
// PS2, displaced.vert on the PC): `frame` its axes (u along the tangent, v down the image, towards
// -bitangent), `centre` its middle, `half_extent` from the centre to each edge, all in model
// space; its texture coordinates go from 0 to 1 across it, as make_cube_face's do. The image is
// borrowed until destroy_displaced_surface returns.
struct DisplacedSurfaceDesc
{
    const DisplacementImage* image = nullptr;
    TangentFrame frame = {};
    Vec3 centre = {};
    f32 half_extent = 1.0f;
};

struct DisplacedSurfaceRecord;
using DisplacedSurfaceId = Handle<DisplacedSurfaceRecord>;

// How a displaced surface is drawn: `height` in model units at a point's height 1 (0: flat),
// `quads` along each side of a patch (the level: 1, 2, 4 or 8), and `wire` for the triangle strips'
// edges as lines in the material's first pass alone.
struct Displacement
{
    f32 height = 0.0f;
    u8 quads = 8;
    bool wire = false;
};

// ---- View/Camera -------------------------------------------------------------------------------

// A camera: its view matrix (math::look_at) and projection. An aspect of 0 takes
// Renderer::display_aspect(). The near plane is at least kMinNear (the PS2 clipper's limit,
// gfx::vu::kClipMinNear), on both platforms alike.
constexpr f32 kMinNear = 0.125f;

struct Camera
{
    Mat4 view = Mat4::identity();
    f32 fov_y = 1.0f; // radians, the full vertical field of view
    f32 aspect = 0.0f;
    f32 near_z = 0.5f;
    f32 far_z = 100.0f;
};

// ---- Lights ------------------------------------------------------------------------------------

// Light colours are linear, 1.0 for full; a sum above 1.0 brightens textures (to 2.0, as the GS's
// MODULATE does). Positions and directions are in world space, +y up.
struct PointLight
{
    Vec3 position = {};
    f32 radius = 1.0f; // the light reaches 0 here: (1 - d²/r²)
    Vec3 color = {};
};

constexpr u32 kMaxPointLights = 4;

struct Lights
{
    Vec3 sky = { 0.3f, 0.3f, 0.3f };        // the ambient a normal pointing up gets...
    Vec3 ground = { 0.1f, 0.1f, 0.1f };     // ...and one pointing down; between them by the normal
    Vec3 direction = { 0.0f, -1.0f, 0.0f }; // the way the directional light shines (unit)
    Vec3 directional = {};                  // its colour (0: none)
    FixedArray<PointLight, kMaxPointLights> points;
};

// ---- Materials ---------------------------------------------------------------------------------

// A pass's blend with what is drawn, in the GS's (A - B) * C + D with C a scalar alpha (0x80 = 1.0).
enum class PassBlend : u8
{
    Opaque,       // Cs, depth written: a material's first pass
    Alpha,        // (Cs - Cd) * As + Cd
    MultiplyDest, // Cd * As: darkens what is drawn by the pass's alpha (up to 2.0 brightens)
    Add,          // Cs * fix + Cd (fix 128 = 1.0)
};

enum class TextureFunction : u8
{
    Modulate, // the texel times the lit vertex colour (128 = 1.0)
    Decal,    // the texel alone
};

// One pass over the mesh: a texture (an indexed one with its palette) or none (the lit colour).
// Later passes draw over the first pass's pixels only (depth tested equal, not written).
struct MaterialPass
{
    TextureId texture = {};
    PaletteId palette = {};
    TextureFilter filter = TextureFilter::Bilinear;
    MipFilter mip_filter = MipFilter::Nearest; // a mipmapped texture's levels
    TextureAddress address_u = TextureAddress::Repeat;
    TextureAddress address_v = TextureAddress::Repeat;
    TextureFunction function = TextureFunction::Modulate;
    PassBlend blend = PassBlend::Opaque;
    u8 fix = 128; // PassBlend::Add's factor
};

constexpr u32 kMaxMaterialPasses = 3;

// The 3D draws a frame holds: static meshes and displaced surfaces together.
constexpr u32 kMaxMeshDraws = 256;

struct Material
{
    FixedArray<MaterialPass, kMaxMaterialPasses> passes; // none: one untextured, opaque pass
    Color color = Color::opaque(255, 255, 255);          // modulates the light (native scale)
};

// ---- A frame, as the backend consumes it (engine-internal) -------------------------------------

constexpr u32 kNoTexture = 0xFFFFFFFFu;

// A sprite with its handles resolved to backend indices (kNoTexture: untextured).
struct DrawSprite
{
    u32 texture = kNoTexture;
    u32 palette = kNoTexture;
    Rect dst = {};
    Rect uv = {};
    Color color = {};
    TextureFilter filter = TextureFilter::Nearest;
    TextureAddress address_u = TextureAddress::Clamp;
    TextureAddress address_v = TextureAddress::Clamp;
    MipFilter mip_filter = MipFilter::None; // None when the texture has one level
    u8 levels = 1;                          // the texture's
};

enum class CanvasCommandType : u8
{
    Triangles, // vertices [first, first + count)
    Sprites,   // sprites [first, first + count)
};

struct CanvasCommand
{
    CanvasCommandType type = CanvasCommandType::Triangles;
    u32 first = 0;
    u32 count = 0;
};

// A material pass with its handles resolved to backend indices (kNoTexture: untextured).
struct DrawPass
{
    u32 texture = kNoTexture;
    u32 palette = kNoTexture;
    TextureFilter filter = TextureFilter::Bilinear;
    TextureAddress address_u = TextureAddress::Repeat;
    TextureAddress address_v = TextureAddress::Repeat;
    TextureFunction function = TextureFunction::Modulate;
    PassBlend blend = PassBlend::Opaque;
    u8 fix = 128;

    // Mips: None when the texture has one level. `texel_density_log2` is log2 of the texels a world
    // unit spans, the draw's transform applied (texture_lod.hpp); each backend makes K from it and
    // its own pixels a unit.
    MipFilter mip_filter = MipFilter::None;
    u8 levels = 1;
    f32 texel_density_log2 = 0.0f;
};

enum class MeshKind : u8
{
    Static,    // a static mesh (StaticLit)
    Displaced, // a displaced surface (Displace)
};

// A 3D draw: a static mesh or a displaced surface (its index in the backend), in call order.
struct DrawMesh
{
    MeshKind kind = MeshKind::Static;
    u32 mesh = 0;
    Mat4 transform;
    FixedArray<DrawPass, kMaxMaterialPasses> passes; // at least one
    Color color;
    Displacement displacement; // MeshKind::Displaced
};

struct FrameData
{
    Color clear_color;

    // 3D, drawn first, in order: the camera's view-projection (math::perspective's depth
    // convention, D-39), the lights, the draws.
    Mat4 view_projection = Mat4::identity();
    f32 focal_y = 1.0f; // the projection's y scale, cot(fov_y / 2): pixels a unit at w = 1 over half the height
    const Lights* lights = nullptr;
    std::span<const DrawMesh> draws;

    // 2D, drawn over the 3D, never depth tested.
    std::span<const CanvasVertex> vertices; // triangle lists: multiples of 3
    std::span<const DrawSprite> sprites;
    std::span<const CanvasCommand> commands; // in drawing order
};

} // namespace ember::renderer
