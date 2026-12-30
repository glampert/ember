// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: texture_lod_tests.cpp
// Brief: Mip level selection (renderer/texture_lod.hpp) on both platforms: log2 and TEX1's 7.4 K
//        (rounding, the clamp), a triangle list's UV density, a transform's smallest scale, K for a
//        sprite, and K for a 3D draw checked against math::perspective itself: a unit projected at
//        known depths covers the pixels LOD = log2(w) + K says it does.
// ================================================================================================

#include "ember/engine/math/matrix.hpp"
#include "ember/engine/math/scalar.hpp"
#include "ember/engine/renderer/texture_lod.hpp"
#include "ember/engine/test/test.hpp"
#include "ember/engine/tests/unit/math/math_test_support.hpp"

using namespace ember;
using namespace ember::renderer;
using math_tests::opaque;

EMBER_TEST(TextureLod, Log2)
{
    EMBER_CHECK_NEAR(lod_log2(opaque(8.0f)), 3.0f, 1e-5f);
    EMBER_CHECK_NEAR(lod_log2(opaque(0.25f)), -2.0f, 1e-5f);
    EMBER_CHECK_NEAR(lod_log2(opaque(3.0f)), 1.5849625f, 1e-5f);
    EMBER_CHECK_EQ(lod_log2(opaque(0.0f)), 0.0f);
    EMBER_CHECK_EQ(lod_log2(opaque(-4.0f)), 0.0f);
}

EMBER_TEST(TextureLod, KIsSixteenthsRoundedAndClamped)
{
    EMBER_CHECK_EQ(lod_to_k(opaque(1.0f)), 16);
    EMBER_CHECK_EQ(lod_to_k(opaque(-2.5f)), -40);
    EMBER_CHECK_EQ(lod_to_k(opaque(0.2f)), 3);  // 3.2 sixteenths
    EMBER_CHECK_EQ(lod_to_k(opaque(0.22f)), 4); // 3.52
    EMBER_CHECK_EQ(lod_to_k(opaque(500.0f)), kLodKMax);
    EMBER_CHECK_EQ(lod_to_k(opaque(-500.0f)), kLodKMin);
}

EMBER_TEST(TextureLod, UvDensityIsUvAreaOverModelArea)
{
    // A 4 x 1 quad mapped 0 to 1 both ways: an area of 4 against 1, a density of 1 / 2.
    const StaticMeshVertex quad[4] = {
        { { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f } },
        { { 4.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f } },
        { { 4.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f } },
        { { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f } },
    };
    const u16 indices[6] = { 0, 1, 2, 0, 2, 3 };
    EMBER_CHECK_NEAR(uv_density(quad, indices), 0.5f, 1e-5f);

    // Every vertex at one texture coordinate: nothing varies, so no density.
    StaticMeshVertex flat[4] = { quad[0], quad[1], quad[2], quad[3] };
    for (StaticMeshVertex& v : flat)
    {
        v.uv = { 0.25f, 0.25f };
    }
    EMBER_CHECK_EQ(uv_density(flat, indices), 0.0f);
    EMBER_CHECK_EQ(uv_density(quad, {}), 0.0f);
}

EMBER_TEST(TextureLod, SmallestScaleIsTheShortestAxis)
{
    Mat4 scaled = Mat4::identity();
    scaled.rows[0].x = opaque(2.0f);
    scaled.rows[1].y = opaque(3.0f);
    scaled.rows[2].z = opaque(0.5f);
    scaled.rows[3] = { 10.0f, 20.0f, 30.0f, 1.0f }; // a translation is no scale
    EMBER_CHECK_NEAR(smallest_scale(scaled), 0.5f, 1e-5f);

    // A flattened transform has no density: no K is right for it.
    Mat4 flat = scaled;
    flat.rows[2].z = opaque(0.0f);
    EMBER_CHECK_EQ(texel_density_log2(256, 256, 1.0f, flat), 0.0f);

    // A rotation about z by 30 degrees keeps every axis unit.
    f32 s = 0.0f;
    f32 c = 0.0f;
    math::sincos(opaque(math::kPi / 6.0f), &s, &c);
    Mat4 rotated = Mat4::identity();
    rotated.rows[0] = { c, s, 0.0f, 0.0f };
    rotated.rows[1] = { -s, c, 0.0f, 0.0f };
    EMBER_CHECK_NEAR(smallest_scale(rotated), 1.0f, 1e-5f);
}

EMBER_TEST(TextureLod, SpriteKIsItsTexelsAPixel)
{
    // 128 texels over 32 pixels: 4 a pixel, level 2.
    EMBER_CHECK_EQ(sprite_lod_k({ 0, 0, 128, 16 }, opaque(32.0f), 16.0f), 32);
    // The larger axis: 64 texels over 64 pixels across, 64 over 16 down.
    EMBER_CHECK_EQ(sprite_lod_k({ 0, 0, 64, 64 }, opaque(64.0f), 16.0f), 32);
    // Magnified: a texel over four pixels, LOD -2 (level 0, MMAG).
    EMBER_CHECK_EQ(sprite_lod_k({ 0, 0, 8, 8 }, opaque(32.0f), 32.0f), -32);
    // Nothing drawn: no ratio.
    EMBER_CHECK_EQ(sprite_lod_k({ 0, 0, 8, 8 }, opaque(0.0f), 0.0f), 0);
}

EMBER_TEST(TextureLod, MeshKMatchesTheProjection)
{
    // A 256 x 256 texture at one UV unit a model unit, through a transform that doubles: a model
    // unit's 256 texels over two world units, 128 a unit.
    Mat4 transform = Mat4::identity();
    transform.rows[0].x = 2.0f;
    transform.rows[1].y = 2.0f;
    transform.rows[2].z = 2.0f;
    const f32 density = texel_density_log2(256, 256, opaque(1.0f), transform);
    EMBER_CHECK_NEAR(density, 7.0f, 1e-4f);

    // The renderer's projection for a 448-line picture: pixels a unit at w = 1 are the focal (its
    // y scale, cot(fov / 2)) over half the lines.
    const f32 fov = opaque(1.0f);
    const Mat4 projection = perspective(fov, 640.0f / 448.0f, 0.5f, 100.0f);
    f32 s = 0.0f;
    f32 c = 0.0f;
    math::sincos(fov * 0.5f, &s, &c);
    const f32 focal = c / s;
    EMBER_CHECK_NEAR(math::abs(projection.rows[1].y), focal, 1e-5f);
    const f32 pixels_per_unit = focal * 0.5f * 448.0f;
    const s32 k = mesh_lod_k(density, pixels_per_unit);

    // At each depth, a unit of the model (two world units after the transform, 256 texels)
    // projected to the screen: its texels a pixel must be 2^LOD, LOD = log2(w) + K, within K's 1/16.
    for (const f32 depth : { 1.0f, 3.0f, 10.0f, 40.0f })
    {
        const Vec4 a = project({ 0.0f, 0.0f, -depth }, projection);
        const Vec4 b = project({ 0.0f, 2.0f, -depth }, projection);
        const f32 pixels = math::abs(b.y / b.w - a.y / a.w) * 0.5f * 448.0f;
        const f32 texels_a_pixel = 256.0f / pixels;

        const f32 lod = lod_log2(a.w) + static_cast<f32>(k) / 16.0f;
        EMBER_CHECK_NEAR(lod, lod_log2(texels_a_pixel), 1.0f / 32.0f);
    }
}
