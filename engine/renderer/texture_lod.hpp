// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: texture_lod.hpp
// Brief: Mip level selection as the GS makes it (rendering.md §2.1), host-safe and the same on
//        both platforms. Per pixel the GS takes LOD = log2(1 / Q) + K (TEX1.LCM 0, L 0), with Q the
//        1 / w its vertices carry, so LOD grows by one each time the distance doubles; K is per
//        draw, chosen here so that LOD is 0 where one texel of level 0 covers one pixel:
//
//          texels a unit (world space)                      = sqrt(width * height) * UV density
//                                                             / the transform's smallest scale
//          pixels a unit at w = 1                           = focal_y * drawing height / 2
//          K                                                = log2(texels a unit / pixels a unit)
//
//        A sprite has Q = 1, so its LOD is K: log2 of its texels a pixel. The PC's shaders take the
//        same LOD from the same K (texel.glsl).
// ================================================================================================
#pragma once

#include "ember/engine/math/types.hpp"
#include "ember/engine/renderer/types.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::renderer
{

// TEX1's K: signed 7.4 fixed point, -128 to 127 15/16.
constexpr s32 kLodKMin = -2048;
constexpr s32 kLodKMax = 2047;

// log2(x) for x > 0 (math::log over ln 2); 0 for x <= 0, where no LOD means anything.
f32 lod_log2(f32 x);

// A LOD in levels to TEX1's K: rounded to the nearest 1/16, clamped to its range.
s32 lod_to_k(f32 lod);

// A triangle list's UV density: the UV area over the model area, square-rooted (UV units a model
// unit). 0 when either area is 0 (no texture varies across it, so no level is wrong).
f32 uv_density(std::span<const StaticMeshVertex> vertices, std::span<const u16> indices);

// The shortest of the transform's three axes (its first three rows): along it the texels are
// packed tightest, so the draw's level follows it (as a GPU takes the larger derivative).
f32 smallest_scale(const Mat4& transform);

// log2 of the texels a world unit spans after `transform`, for a texture of width x height drawn
// at `uv_density`; 0 when the density or the scale is 0.
f32 texel_density_log2(u32 width, u32 height, f32 uv_density, const Mat4& transform);

// K for a 3D draw: `texel_density_log2` (above) against `pixels_per_unit` at w = 1.
s32 mesh_lod_k(f32 texel_density_log2, f32 pixels_per_unit);

// K for a sprite of `uv` texels drawn over `pixel_width` x `pixel_height` pixels of the target:
// the larger of its two texels-a-pixel ratios.
s32 sprite_lod_k(const Rect& uv, f32 pixel_width, f32 pixel_height);

} // namespace ember::renderer
