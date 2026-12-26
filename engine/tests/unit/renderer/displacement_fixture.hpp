// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: displacement_fixture.hpp
// Brief: A renderer::DisplacementImage made in memory for the tests (displacement, displaced
//        surfaces, VU1's Displace): every level's points from a height function of (u, v) with
//        constant gradients, laid out patch by patch as ember-tex lays them out, its relief flat.
// ================================================================================================
#pragma once

#include "ember/engine/math/scalar.hpp"
#include "ember/engine/renderer/displacement_image.hpp"

namespace ember::test_fixtures
{

struct TestDisplacement
{
    static constexpr u32 kMaxPoints = renderer::displacement_level_points(renderer::kDisplacementMaxQuads);

    alignas(64) renderer::DisplacementPoint points[renderer::kDisplacementLevels][kMaxPoints] = {};
    alignas(64) u8 relief[128 * 128] = {};
    Vec3 relief_normals[1] = { { 0.0f, 0.0f, 1.0f } };
    renderer::DisplacementImage image;

    static s16 lane(f32 value)
    {
        const f32 scaled = math::clamp(value * 32768.0f, -32767.0f, 32767.0f);
        return static_cast<s16>(scaled < 0.0f ? scaled - 0.5f : scaled + 0.5f);
    }

    // Heights `height(u, v)` (u across, v down, 0 to 1) with the gradients `gu`, `gv` everywhere,
    // a lane's 1.0 at `gradient_scale`.
    void build(f32 (*height)(f32 u, f32 v), f32 gu, f32 gv, f32 gradient_scale)
    {
        for (u32 level = 0; level < renderer::kDisplacementLevels; ++level)
        {
            const u32 quads = 1u << level;
            const f32 n = static_cast<f32>(renderer::kDisplacementPatches * quads);
            u32 at = 0;
            for (u32 py = 0; py < renderer::kDisplacementPatches; ++py)
            {
                for (u32 px = 0; px < renderer::kDisplacementPatches; ++px)
                {
                    const u32 start = at;
                    for (u32 j = 0; j <= quads; ++j)
                    {
                        for (u32 i = 0; i <= quads; ++i)
                        {
                            const f32 u = static_cast<f32>(px * quads + i) / n;
                            const f32 v = static_cast<f32>(py * quads + j) / n;
                            points[level][at++] = { lane(height(u, v)), lane(gu / gradient_scale),
                                                    lane(gv / gradient_scale), 0 };
                        }
                    }
                    for (; at < start + renderer::displacement_patch_stride(quads); ++at)
                    {
                        points[level][at] = {};
                    }
                }
            }
            image.levels[level] = { points[level], renderer::displacement_level_points(quads) };
        }

        image.name = "Test";
        image.size = 128;
        image.gradient_scale = gradient_scale;
        image.depth = 0.05f;
        image.relief_format = renderer::TextureFormat::Indexed8;
        image.relief_indices = { relief, sizeof(relief) };
        image.relief_normals = relief_normals;
        image.relief_normal_count = 1;
    }
};

} // namespace ember::test_fixtures
