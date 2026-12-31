// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: displacement_image.hpp
// Brief: A displacement map (R6, D-66; cooked by ember-cook's `displacement` kind into an `.edis`,
//        loaded as a renderer::DisplacementAsset, D-71): a square surface's height-map points at
//        four levels of detail, which VU1's Displace program (and the PC's displaced.vert) moves
//        out along the surface's normal, and the normals of the relief they leave out, lit on the
//        EE every frame into a palette for the asset's relief texture as bump-cube lights its
//        normal maps (D-65).
//
//   const renderer::DisplacementAsset* bricks = assets().get(m_bricks);
//   const DisplacedSurfaceId face = renderer.create_displaced_surface({ &bricks->image, frame, centre, 1.0f });
//   pass.texture = bricks->relief; // through a palette lit from bricks->image.relief_normals
//
// A surface is kDisplacementPatches x kDisplacementPatches patches. At a level of L quads a patch
// side (1, 2, 4 or 8), each patch is (L + 1)^2 points row by row (u across, v down the image),
// its edge points repeated so it is one DMA transfer, padded to whole qwords: the patches follow
// one another, row by row, in that level's array. The borders' heights are exactly 0, so surfaces
// that meet at an edge share their border points at every level. The arrays are aligned for DMA
// (in a cooked file, or a test's memory) and borrowed by the renderer, as a texture's pixels are.
// ================================================================================================
#pragma once

#include "ember/engine/math/types.hpp"
#include "ember/engine/renderer/types.hpp"

#include <span>

namespace ember::renderer
{

// A point as VU1 UNPACKs it (V4_16): its height and its two gradients, each read as value / 32768
// (kDisplacementLaneScale; VU1's itof15). The height is 0 to 1; a gradient times the image's
// gradient_scale is the height's slope per side length, along u (to the right) and v (down the
// image).
struct DisplacementPoint
{
    s16 height;
    s16 gradient_u;
    s16 gradient_v;
    s16 pad;
};
static_assert(sizeof(DisplacementPoint) == 8, "a V4_16 vector");

constexpr f32 kDisplacementLaneScale = 1.0f / 32768.0f;

// Patches along each side of a surface, and the levels (quads along each side of a patch).
constexpr u32 kDisplacementPatches = 8;
constexpr u32 kDisplacementLevels = 4;
constexpr u32 kDisplacementMaxQuads = 8;

// The level of `quads` (1, 2, 4 or 8) as an index into DisplacementImage::levels, or
// kDisplacementLevels for any other count.
constexpr u32 displacement_level(u32 quads)
{
    return quads == 1 ? 0 : (quads == 2 ? 1 : (quads == 4 ? 2 : (quads == 8 ? 3 : kDisplacementLevels)));
}

// What a patch of `quads` quads a side holds, and what it takes in its level's array (whole qwords).
constexpr u32 displacement_patch_points(u32 quads)
{
    return (quads + 1) * (quads + 1);
}

constexpr u32 displacement_patch_stride(u32 quads)
{
    return (displacement_patch_points(quads) + 1) & ~1u;
}

// A level's points: every patch's.
constexpr u32 displacement_level_points(u32 quads)
{
    return kDisplacementPatches * kDisplacementPatches * displacement_patch_stride(quads);
}

struct DisplacementImage
{
    const char* name = nullptr;
    u16 size = 0; // the relief map's width and height: a power of two (512)

    f32 gradient_scale = 1.0f; // a gradient lane's 1.0, in height per side length
    f32 depth = 0.0f;          // the displacement at height 1 over the side the relief was made for

    // Level i has 1 << i quads a patch side: displacement_level_points(1 << i) points each.
    std::span<const DisplacementPoint> levels[kDisplacementLevels];

    // The relief the points leave out (an index map, its texture the asset's): unit tangent-space
    // normals at `depth` (NormalGL: +x along u, +y up the image, +z out); renderer::scale_relief
    // takes them to the height a frame draws at.
    const Vec3* relief_normals = nullptr;
    u16 relief_normal_count = 0; // at most 256 for Indexed8
};

} // namespace ember::renderer
