// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: backend.hpp
// Brief: renderer::Backend on PC: its constants, shader interface blocks, resources and state.
//
// Private to backend.cpp, its only includer: SDK and graphics API types stay out of
// engine/renderer/backend.hpp (D-31).
// ================================================================================================
#pragma once

#include "ember/engine/containers/array.hpp"
#include "ember/engine/math/types.hpp"
#include "ember/engine/pc/gfx/vk/buffer.hpp"
#include "ember/engine/pc/gfx/vk/device.hpp"
#include "ember/engine/pc/gfx/vk/frame.hpp"
#include "ember/engine/pc/gfx/vk/image.hpp"
#include "ember/engine/pc/gfx/vk/pipeline.hpp"
#include "ember/engine/pc/gfx/vk/swapchain.hpp"
#include "ember/engine/pc/gfx/vk/upload.hpp"
#include "ember/engine/renderer/displacement.hpp"
#include "ember/engine/renderer/display.hpp"
#include "ember/engine/renderer/lighting.hpp"
#include "ember/engine/renderer/types.hpp"

namespace ember::renderer::detail
{

namespace vk = gfx::vk;

// ---- Constants / Uniform buffers --------------------------------------------------------------

// The target's colour: RGBA8, so a capture is a byte copy (alpha dropped).
constexpr VkFormat kTargetFormat = VK_FORMAT_R8G8B8A8_UNORM;

// The splash's scale is whole multiples of this canvas (1 at the PS2's size).
constexpr u32 kSplashReferenceWidth = 640;
constexpr u32 kSplashReferenceHeight = 448;

// A minimised window has nothing to present to: the loop sleeps this long a frame instead.
constexpr u32 kMinimisedSleepUs = 16'000;

struct CanvasConstants
{
    f32 pixel_to_ndc[2];
};

// sprite.vert and sprite.frag's constants.
struct SpriteConstants
{
    f32 rect[4];  // x, y, width, height in target pixels
    f32 uv[4];    // x, y, width, height in texels
    f32 color[4]; // the modulating colour, 0 to 1
    f32 pixel_to_ndc[2];
    f32 texture_size[2];
    s32 mode[4]; // 0 untextured, 1 RGBA, 2 indexed; bilinear; clamp u; clamp v
    s32 mip[4];  // levels; renderer::MipFilter; K in sixteenths (texture_lod.hpp); unused
};

static_assert(sizeof(SpriteConstants) == 96, "sprite.vert's push constants");

constexpr s32 kSpriteUntextured = 0;
constexpr s32 kSpriteRgba = 1;
constexpr s32 kSpriteIndexed = 2;

// static_mesh.vert's Draw block (std140): the draw's renderer::ModelLights and material scale.
struct StaticMeshUniforms
{
    Mat4 model_view_projection;
    Vec4 up;
    Vec4 ground;
    Vec4 sky_delta;
    Vec4 to_light;
    Vec4 directional;
    Vec4 point_position[kMaxPointLights]; // w: 1 / r²
    Vec4 point_color[kMaxPointLights];
    Vec4 material;
};

static_assert(sizeof(StaticMeshUniforms) == 288, "static_mesh.vert's Draw block");

// displaced.vert's Draw block (std140): static_mesh.vert's, then the surface's shape at the draw's
// height and level (renderer::DisplacedShape).
struct DisplacedUniforms
{
    StaticMeshUniforms lit;
    Vec4 origin;
    Vec4 step_u;
    Vec4 step_v;
    Vec4 displace;
    Vec4 slope_u;
    Vec4 slope_v;
    Vec4 normal;
    Vec4 grid; // x: points a row; y: ST from a point to the next
};

static_assert(sizeof(DisplacedUniforms) == 288 + 8 * 16, "displaced.vert's Draw block");

// static_mesh.frag's push constants: one pass.
struct StaticMeshPassConstants
{
    s32 texture_mode[4]; // 0 untextured, 1 RGBA, 2 indexed; bilinear; clamp u; clamp v
    s32 pass_mode[4];    // 0 Modulate, 1 Decal; the PassBlend
    f32 texture_size_fix[4];
    s32 mip[4]; // levels; renderer::MipFilter; K in sixteenths (texture_lod.hpp); unused
};

static_assert(sizeof(StaticMeshPassConstants) == 64, "static_mesh.frag's push constants");

constexpr u32 kPassBlends = 4; // PassBlend's values

// A texture: its image (RGBA8 or R8_UINT), resident for its whole life. Indexed4 is held a byte an
// index and Rgba5551 as RGBA8 (texture_texels).
struct Texture
{
    vk::Image image;
    u32 levels = 1;
    bool indexed = false;
    bool live = false;
};

// A static mesh: its vertices (StaticMeshVertex as they are) and u16 indices, on the GPU.
struct StaticMesh
{
    vk::Buffer vertices;
    vk::Buffer indices;
    u32 index_count = 0;
    bool live = false;
};

// A displaced surface: its description, and each level's points in grid order (renderer::
// DisplacementPoint as baked, (n + 1)^2 of them), which displaced.vert reads by vertex index.
struct DisplacedSurface
{
    DisplacedSurfaceDesc desc;
    vk::Buffer points[kDisplacementLevels];
    bool live = false;
};

// A level's index buffer, the same for every surface: each patch's rows of quads as triangle
// strips (top and bottom points alternating, as VU1's Displace sends them), restarted between rows.
struct DisplacedLevel
{
    vk::Buffer indices;
    u32 index_count = 0;
};

constexpr u16 kRestartIndex = 0xFFFF;

// A palette: a 256 x 1 RGBA8 image in the GS scale, and its colours until the next frame uploads them.
struct Palette
{
    vk::Image image;
    u32 colors[kPaletteColors] = {};
    bool live = false;
    bool dirty = false;
};

// ---- Backend State ----------------------------------------------------------------------------

struct BackendState
{
    vk::Device device;
    vk::Swapchain swapchain;
    vk::Frames frames;
    vk::UploadQueue uploads;
    bool windowed = false;

    // The render target, and the depth format it and the scene pipelines were made for.
    vk::Image color;
    vk::Image depth;
    VkFormat depth_format = VK_FORMAT_UNDEFINED; // also DepthFormat::None's: no depth image
    bool scene_pipelines = false;                // built for depth_format

    vk::Pipeline canvas;  // into the target
    vk::Pipeline sprite;  // into the target
    vk::Pipeline present; // into the swapchain

    // Static mesh passes into the target: by PassBlend, then depth written (a first pass) or not.
    vk::Pipeline static_mesh[kPassBlends][2];

    // Displaced surface passes the same way (triangle strips), and wire mode's line strips.
    vk::Pipeline displaced[kPassBlends][2];
    vk::Pipeline displaced_wire;

    Array<Texture> textures;
    Array<Palette> palettes;
    Array<StaticMesh> meshes;
    Array<DisplacedSurface> surfaces;
    DisplacedLevel levels[kDisplacementLevels];

    // Bound where a sprite has no texture, or no texture of a kind: the descriptors are always full.
    vk::Image unused_rgba;
    vk::Image unused_indices;
    VkFormat present_format = VK_FORMAT_UNDEFINED;

    vk::Buffer readback; // captures

    Config config;
    DisplayConfig display;
    DisplayConfig pending_display;
    bool display_pending = false;
};

} // namespace ember::renderer::detail
