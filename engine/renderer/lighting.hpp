// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: lighting.hpp
// Brief: Per-vertex lighting of static meshes: the lights moved into a draw's model space,
//        which both backends send per draw, and a CPU reference of the formula VU1's StaticLit
//        and the PC's static_mesh.vert compute. Tests and --verify models use the reference.
//
// For a vertex at `p` with unit normal `n`, all in model space:
//
//   lit = ground + (sky - ground) * (dot(n, up) * 0.5 + 0.5) // the hemisphere ambient
//       + directional * max(0, dot(n, to_light))
//       + sum over the point lights: color * max(0, dot(n, d)) / |d| * max(0, 1 - |d|² / r²),
//         d = position - p
//
// and the vertex's colour, in the GS scale (128 = 1.0) on both platforms, is
//
//   rgb = min(lit * vertex.rgb * material.rgb * 128 / 255², 255) // rounded to the nearest
//   a   = min(vertex.a * material.a * 128 / opaque², 255)        // opaque: kColorAlphaOpaque
//
// Rounded, not truncated (VU1 adds 0.5 before its ftoi0): white lit at exactly 1.0 is 128,
// MODULATE's identity, where float rounding would truncate 127.99 to 127.
//
// Moving the lights instead of the normals costs one conversion per draw instead of one per
// vertex. It needs a uniform scale (asserted in Debug): a point light's radius scales by it.
// ================================================================================================
#pragma once

#include "ember/engine/math/types.hpp"
#include "ember/engine/renderer/types.hpp"

namespace ember::renderer
{

// Every member starts at 0: the lights a scene does not have are black, which the backends send
// as they are (VU1 and the PC shader light all four).
struct ModelPointLight
{
    Vec3 position = {};
    f32 inv_radius_sq = 0.0f; // 1 / r², in model units
    Vec3 color = {};          // 0 for a light that is not there
};

// A draw's lights in its model space.
struct ModelLights
{
    Vec3 up = {};        // world +y, unit
    Vec3 ground = {};    // the hemisphere's bottom colour...
    Vec3 sky_delta = {}; // ...and sky - ground
    Vec3 to_light = {};  // towards the directional light, unit
    Vec3 directional = {};
    ModelPointLight points[kMaxPointLights];
};

// The lights in the model space of a draw with `transform` (a rotation, a uniform scale and a
// translation).
ModelLights to_model_space(const Lights& lights, const Mat4& transform);

// The lit colour of a vertex (1.0 = full), unclamped.
Vec3 light_vertex(const ModelLights& lights, const Vec3& position, const Vec3& normal);

// The multipliers that take lit * vertex colour to the GS scale: rgb = material * 128 / 255²,
// a = material alpha * 128 / opaque² (the vertex alpha is native too).
Vec4 material_scale(Color material);

// A lit vertex's colour as both backends output it: GS scale, 128 = 1.0, up to 255.
struct GsColor
{
    u8 r = 0;
    u8 g = 0;
    u8 b = 0;
    u8 a = 0;
};

GsColor shade(const Vec3& lit, Color vertex, Color material);

} // namespace ember::renderer
