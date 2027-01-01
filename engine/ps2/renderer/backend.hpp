// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: backend.hpp
// Brief: renderer::Backend on PS2: its constants, resources and state.
//
// Private to backend.cpp, its only includer: SDK and graphics API types stay out of
// engine/renderer/backend.hpp (D-31).
// ================================================================================================
#pragma once

#include "ember/engine/containers/array.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/ps2/gfx/dma/frames.hpp"
#include "ember/engine/ps2/gfx/gs/device.hpp"
#include "ember/engine/ps2/gfx/vif/vif.hpp"
#include "ember/engine/ps2/gfx/vram/texture_cache.hpp"
#include "ember/engine/ps2/gfx/vu/program_manager.hpp"
#include "ember/engine/ps2/gfx/vu/programs.hpp"
#include "ember/engine/ps2/gfx/vu/static_lit.hpp"
#include "ember/engine/renderer/batching.hpp"
#include "ember/engine/renderer/displacement.hpp"
#include "ember/engine/renderer/types.hpp"

#include "vu/canvas_triangles.vusl.hpp"

namespace ember::renderer::detail
{

namespace gs = gfx::gs;
namespace dma = gfx::dma;
namespace vif = gfx::vif;
namespace vram = gfx::vram;
namespace vu = gfx::vu;
namespace canvas = vusl::CanvasTriangles;

// ------------------------------------------------------------------------------------------------
// Backend internal state

// Vertices per VU1 batch: what a double-buffer half holds, in whole triangles.
constexpr u32 kMaxBatchVertices =
    next_triangle_batch(static_cast<u32>(canvas::kBatchMaxCount), static_cast<u32>(canvas::kBatchMaxCount));

static_assert(kMaxBatchVertices >= 3, "a double-buffer half holds a batch of at least one triangle");
static_assert(sizeof(canvas::Batch) == canvas::kBatchVertices * 16, "the vertices follow the batch head");
static_assert(sizeof(canvas::Vertex) == canvas::kBatchVerticesStride * 16, "a vertex is two qwords");
static_assert(canvas::BatchQwords(kMaxBatchVertices) <= vif::kMaxUnpackVectors, "a batch is one UNPACK");

// Two chain rings (budgets.md); a frame that outgrows one restarts it, logged.
constexpr u32 kChainRingBytes = 256 * 1024;

// The DIRECT block that opens a frame: the environment and the clear.
constexpr u32 kFrameStateQwords = 48;

// A texture as the backend keeps it: what the cache uploads.
struct Texture
{
    vram::TextureImage image;
    u32 width_log2 = 0;
    u32 height_log2 = 0;
    u32 levels = 1;       // mip levels: one for every runtime texture
    bool indexed = false; // PSMT8 or PSMT4, with a palette's CLUT
    bool live = false;
    // A cooked texture's levels 1-6 in its memory image: TBP from its placement, and TBW.
    u32 level_block[kMaxTextureLevels] = {};
    u32 level_width_64[kMaxTextureLevels] = {};
};

// A static mesh: its StaticLit batches (vu::build_static_lit_batches) in one buffer, written back
// from the D-cache and REF'd by every frame that draws it.
struct StaticMesh
{
    mem::UniquePtr<Qword[]> buffer;
    mem::UniquePtr<vu::StaticLitBatch[]> batches;
    u32 batch_count = 0;
    bool live = false;
};

// A displaced surface: its description; the frames REF its image's points in place (Displace, D-66).
struct DisplacedSurface
{
    DisplacedSurfaceDesc desc;
    bool live = false;
};

// A palette: its CLUT (16 x 16 PSMCT32 in CSM1 order) as the frame uploads it.
constexpr u32 kClutQwords = 64;
constexpr u32 kClutBlocks = 4;

struct BackendState
{
    gs::Device device;
    dma::Frames frames;
    vu::ProgramManager programs;
    vu::FrameConstants frame_constants;
    vu::ProgramStats reported; // the program stats at the last frame's counters

    // Textures (the texture cache, rendering.md §1.5) and palettes (CLUT slots at the top of the
    // texture range, always resident; D-61).
    Array<Texture> textures;
    vram::TextureCache cache;
    mem::UniquePtr<Qword[]> cluts; // max_palettes x kClutQwords
    Array<u8> palette_live;
    Array<u8> palette_dirty;
    u32 clut_base = 0; // the first palette's CLUT block
    TextureStats texture_stats; // the last frame's, and the mode's VRAM

    Array<StaticMesh> meshes;
    Array<DisplacedSurface> surfaces;

    // Canvas pixels to window coordinates (the frame constants' canvas mapping, for sprites).
    f32 canvas_scale_y = 1.0f;
    f32 canvas_width = 0.0f; // the canvas, in its pixels: sprites are clipped to it
    f32 canvas_height = 0.0f;
    f32 origin_x = 0.0f;
    f32 origin_y = 0.0f;
    gs::DisplayMode pending_mode;
    bool mode_pending = false;
    bool pipelined = true;

    // The frame drawn last, shown at the next kick (pipelined) or at once.
    u32 show_buffer = 0;
    dma::Fence show_fence = 0; // the frame's chain, which must have drawn before it is shown
    bool show_pending = false;

    // Copied into each batch: its head (the count and the GIF tag, its NLOOP set per batch).
    alignas(16) canvas::Batch batch_head = {};
};

} // namespace ember::renderer::detail
