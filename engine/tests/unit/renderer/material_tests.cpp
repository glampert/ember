// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: material_tests.cpp
// Brief: A material as ember_add_material bakes it (renderer/material_image.hpp, D-64): bump-cube's
//        bricks at 128 x 128 (engine/tests/CMakeLists.txt).
// ================================================================================================

#include "ember/engine/math/vector.hpp"
#include "ember/engine/renderer/material_image.hpp"
#include "ember/engine/test/test.hpp"

#include "material/test_bricks.material.hpp"

using namespace ember;
using namespace ember::renderer;

EMBER_TEST(Material, BakedAsAsked)
{
    const MaterialImage& m = material::kTestBricks;
    EMBER_CHECK(m.name != nullptr && m.name[0] == 'T');
    EMBER_CHECK_EQ(m.width, 128u);
    EMBER_CHECK_EQ(m.height, 128u);
    EMBER_CHECK(m.color_format == TextureFormat::Indexed8);
    EMBER_CHECK(m.normal_format == TextureFormat::Indexed8);
    EMBER_CHECK_EQ(m.color_indices.size(), 128u * 128u);
    EMBER_CHECK_EQ(m.normal_indices.size(), 128u * 128u);
    EMBER_CHECK_EQ(m.normal_count, 256u);

    // DMA-able: the index arrays start on a D-cache line.
    EMBER_CHECK_EQ(reinterpret_cast<usize>(m.color_indices.data()) % 64, 0u);
    EMBER_CHECK_EQ(reinterpret_cast<usize>(m.normal_indices.data()) % 64, 0u);
}

EMBER_TEST(Material, PalettesAreOpaqueAndNormalsUnit)
{
    const MaterialImage& m = material::kTestBricks;

    u32 not_opaque = 0;
    for (u32 i = 0; i < kPaletteColors; ++i)
    {
        not_opaque += m.color_palette[i].a == 0x80 ? 0u : 1u;
    }
    EMBER_CHECK_EQ(not_opaque, 0u);

    // Unit normals, and a bricks normal map faces mostly out of the surface (+z).
    u32 not_unit = 0;
    f32 z_sum = 0.0f;
    for (u32 i = 0; i < m.normal_count; ++i)
    {
        const f32 length_sq = length_squared(m.normals[i]);
        not_unit += length_sq > 0.9999f && length_sq < 1.0001f ? 0u : 1u;
        z_sum += m.normals[i].z;
    }
    EMBER_CHECK_EQ(not_unit, 0u);
    EMBER_CHECK(z_sum / static_cast<f32>(m.normal_count) > 0.5f);

    // The maps use their palettes: many distinct indices, not a handful.
    bool colour_used[256] = {};
    bool normal_used[256] = {};
    for (const u8 index : m.color_indices)
    {
        colour_used[index] = true;
    }
    for (const u8 index : m.normal_indices)
    {
        normal_used[index] = true;
    }
    u32 colours = 0;
    u32 normals = 0;
    for (u32 i = 0; i < 256; ++i)
    {
        colours += colour_used[i] ? 1u : 0u;
        normals += normal_used[i] ? 1u : 0u;
    }
    EMBER_CHECK(colours > 128u);
    EMBER_CHECK(normals > 128u);
}
