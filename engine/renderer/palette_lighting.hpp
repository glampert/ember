// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: palette_lighting.hpp
// Brief: Per-texel lighting by palette (rendering.md §2.6, D-65): a normal map's palette normals lit
//        on the EE into a palette, alpha the relief, RGB the highlight.
//
// A normal map is a palette of unit normals in tangent space (NormalGL: +x along u, +y up the
// image, +z out) and an index per texel (ember-tex material, D-64). Each frame, a surface lights its
// normals into a palette and draws the normal map through it twice over its lit colour pass:
//
//   pass 2: Modulate, PassBlend::MultiplyDest   Cd * relief      (the palette's alpha, 0x80 = 1)
//   pass 3: Modulate, PassBlend::Add, FIX 128   Cd + highlight   (the palette's RGB, times the
//                                                                 vertex light: the highlight's window)
//
// The relief is a ratio: the light a normal gets over the light the surface's own normal gets,
// both counting the hemisphere ambient, the directional light and the point lights by luminance. A
// texel facing the way the surface does is exactly 0x80, so the per-vertex lighting of pass 1
// (falloff, the lights' colours) stays, and pass 2 adds the texel's shape. The GS's MultiplyDest
// multiplies by one alpha, so the relief cannot carry colour; the highlight can.
//
// Every light is taken at one point (`centre`): its direction, its falloff and the half vector
// towards `eye`. That suits a surface small next to its distance from the light (a cube face).
//
//   const ModelLights lights = to_model_space(scene_lights, transform);
//   light_relief_palette(lights, cube_face_frame(CubeFace::PosZ), { 0, 0, 1 }, eye_in_model, normals, {}, colors);
//   renderer.update_palette(face_palette, colors);
//
// A displaced surface's relief (renderer/displacement_image.hpp) is made at one depth: a frame
// drawing it at another height scales it first (scale_relief, renderer::relief_scale).
// ================================================================================================
#pragma once

#include "ember/engine/renderer/lighting.hpp"
#include "ember/engine/renderer/types.hpp"

#include <span>

namespace ember::renderer
{

struct ReliefLighting
{
    u32 specular_power = 32; // the highlight's exponent: a power of two from 1 to 256
    f32 specular = 0.6f;     // the highlight's strength (1: a light of 1.0 head-on gives 255)
};

// Lights `normals` (tangent space, unit; at most kPaletteColors) for a surface whose tangent space is
// `frame` (model space), at `centre`, seen from `eye` (model space): `out[i]` for normals[i], alpha
// the relief (0x80 = the surface's own normal, clamped to 0xFF), RGB the highlight (0 to 255). Entries
// past normals.size() are flat: alpha 0x80, no highlight.
void light_relief_palette(const ModelLights& lights, const TangentFrame& frame, const Vec3& centre, const Vec3& eye,
                          std::span<const Vec3> normals, const ReliefLighting& params,
                          std::span<PaletteColor, kPaletteColors> out);

// Unit tangent-space normals made at one depth (a DisplacementImage's relief) at `scale` times it:
// each normal's slopes (x / z, y / z) times `scale`, renormalized; 0 gives +z, 1 the normals as
// they are. `out` holds at least normals.size().
void scale_relief(std::span<const Vec3> normals, f32 scale, std::span<Vec3> out);

} // namespace ember::renderer
