// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: material_image.hpp
// Brief: A material baked at build time (R4, D-64; `ember-tex material`, cmake/EmberTex.cmake): a
//        colour map as an indexed texture and its palette, and a tangent-space normal map as an
//        indexed texture and a palette of unit normals, which bump-cube (R5) lights on the EE into
//        a colour palette every frame.
//
//   ember_add_material(my-game NAME Bricks COLOR assets/Bricks_Color.jpg NORMAL assets/Bricks_NormalGL.jpg)
//   #include "material/bricks.material.hpp"
//   const MaterialImage& bricks = ember::material::kBricks;
//   const TextureId colour = renderer.create_texture({ bricks.color_format, bricks.width, bricks.height,
//                                                      bricks.color_indices });
//   const PaletteId palette = renderer.create_palette({ bricks.color_palette, kPaletteColors });
//
// The formats are stored so a later Indexed4 (16-entry palettes, M4) changes the data, not this
// struct; R4 writes Indexed8. The arrays are static, aligned for DMA and borrowed by the textures
// made from them, as a font's are.
// ================================================================================================
#pragma once

#include "ember/engine/math/types.hpp"
#include "ember/engine/renderer/types.hpp"

#include <span>

namespace ember::renderer
{

struct MaterialImage
{
    const char* name = nullptr;
    u16 width = 0; // both maps: a power of two (512)
    u16 height = 0;

    // The colour map: an index a texel into the palette, which is in the GS scale (alpha 0x80) and
    // in linear order (Renderer::create_palette reorders it for the GS).
    TextureFormat color_format = TextureFormat::Indexed8;
    std::span<const u8> color_indices;
    const PaletteColor* color_palette = nullptr; // kPaletteColors entries for Indexed8

    // The normal map: an index a texel into `normals`, unit tangent-space normals: +x along u (to
    // the texture's right), +y up the image (towards -v), +z out of the surface (NormalGL).
    TextureFormat normal_format = TextureFormat::Indexed8;
    std::span<const u8> normal_indices;
    const Vec3* normals = nullptr;
    u16 normal_count = 0; // 256 for Indexed8
};

} // namespace ember::renderer
