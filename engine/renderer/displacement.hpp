// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: displacement.hpp
// Brief: Displaced surfaces (R6, D-66; rendering.md §2.6): a draw's surface at its height and
//        level as both backends send it, and a CPU reference of the per-point formula VU1's
//        Displace and the PC's displaced.vert compute. Tests and the PS2's patch bounds use it.
//
// A surface of half extent e, frame (T, B, N) and centre C, drawn at height H with L quads a patch
// side, has n = kDisplacementPatches * L quads a side. Its point at grid (i, j), 0 to n (i along
// u, j down the image), with baked height h and gradients gu, gv (lanes over 32768) is
//
//   base     = C - T e + B e + T (2e / n) i - B (2e / n) j
//   position = base + N H h
//   normal   = normalize(N - T (H / 2e) gs gu + B (H / 2e) gs gv)    gs: the image's gradient_scale
//   st       = (i / n, j / n)
//
// the normal of the surface base + N H h(u, v): its height's slope over the side, 2e, tilts the
// normal against the slope's direction (+v is -B). The lights are those of a static mesh's vertex
// (renderer/lighting.hpp) with a white vertex colour.
//
//   const DisplacedShape shape = displaced_shape(desc, 0.12f, 8);
//   const DisplacedVertex v = displace_point(shape, *desc.image, i, j);
// ================================================================================================
#pragma once

#include "ember/engine/math/types.hpp"
#include "ember/engine/renderer/displacement_image.hpp"
#include "ember/engine/renderer/lighting.hpp"
#include "ember/engine/renderer/types.hpp"

namespace ember::renderer
{

// A draw's surface in its model space at its height and level.
struct DisplacedShape
{
    Vec3 origin = {};   // grid (0, 0) before displacement: the corner at u = 0, v = 0
    Vec3 step_u = {};   // from a point to the next along u: T * 2e / n
    Vec3 step_v = {};   // ...along v: -B * 2e / n
    Vec3 displace = {}; // N * H: a point moves this times its height
    Vec3 slope_u = {};  // -T * H / 2e * gs: added to N per unit of the gradient along u
    Vec3 slope_v = {};  // B * H / 2e * gs: ...along v
    Vec3 normal = {};   // N
    f32 st_step = 0.0f; // 1 / n
    u32 quads = 0;      // L: quads along each side of a patch
    u32 points = 0;     // n + 1 along each side of the surface
};

// The shape of `surface` (an image's) at `height` and `quads` quads a patch side (1, 2, 4 or 8).
DisplacedShape displaced_shape(const DisplacedSurfaceDesc& surface, f32 height, u32 quads);

// The baked point at grid (i, j) of the surface (0 to shape.points - 1) at the shape's level: the
// patch's that holds it, the last patch's at the far edges.
const DisplacementPoint& displacement_point_at(const DisplacementImage& image, u32 quads, u32 i, u32 j);

struct DisplacedVertex
{
    Vec3 position;
    Vec3 normal; // unit
    Vec2 st;
};

// The point at grid (i, j) of the surface, as the backends compute it.
DisplacedVertex displace_point(const DisplacedShape& shape, const DisplacementImage& image, u32 i, u32 j);

// renderer::material_scale with a displaced point's colour, white, folded in: lit * this is the
// point's GS colour (renderer::shade of a white vertex), as both backends compute it.
Vec4 displaced_material_scale(Color material);

// The factor that takes the relief's normals (made at image.depth) to a draw at `height` of a
// surface of `half_extent`: renderer::scale_relief's `scale`.
f32 relief_scale(const DisplacementImage& image, f32 height, f32 half_extent);

} // namespace ember::renderer
