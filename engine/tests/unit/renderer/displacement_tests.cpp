// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: displacement_tests.cpp
// Brief: Displaced surfaces' reference (renderer/displacement.hpp): the shape a surface takes at a
//        height and level, a point's position, normal and ST, finding a point in its patch, the
//        white vertex folded into the material scale, the relief's scale; and scale_relief
//        (renderer/palette_lighting.hpp).
// ================================================================================================

#include "ember/engine/math/scalar.hpp"
#include "ember/engine/math/vector.hpp"
#include "ember/engine/renderer/displacement.hpp"
#include "ember/engine/renderer/lighting.hpp"
#include "ember/engine/renderer/palette_lighting.hpp"
#include "ember/engine/renderer/static_mesh_builder.hpp"
#include "ember/engine/test/test.hpp"

#include "ember/engine/tests/unit/renderer/displacement_fixture.hpp"

using namespace ember;
using namespace ember::renderer;

namespace
{

static test_fixtures::TestDisplacement s_image;

f32 flat(f32 /*u*/, f32 /*v*/)
{
    return 0.0f;
}

f32 ramp_u(f32 u, f32 /*v*/)
{
    return u * 0.5f;
}

// Each point's height its grid position: i + 9 j at level 8, in lanes, to find it again.
f32 coded(f32 u, f32 v)
{
    return (u * 64.0f + v * 64.0f * 65.0f) / 32768.0f;
}

void check_vec3(test::Context& ember_ctx, const Vec3& got, const Vec3& want, f32 tolerance = 1e-5f)
{
    EMBER_CHECK_NEAR(got.x, want.x, tolerance);
    EMBER_CHECK_NEAR(got.y, want.y, tolerance);
    EMBER_CHECK_NEAR(got.z, want.z, tolerance);
}

} // namespace

EMBER_TEST(Displacement, LevelsAndPatchesAreWholeQwords)
{
    EMBER_CHECK_EQ(displacement_level(1), 0u);
    EMBER_CHECK_EQ(displacement_level(8), 3u);
    EMBER_CHECK_EQ(displacement_level(3), kDisplacementLevels);
    EMBER_CHECK_EQ(displacement_patch_points(8), 81u);
    EMBER_CHECK_EQ(displacement_patch_stride(8), 82u);
    EMBER_CHECK_EQ(displacement_patch_stride(1), 4u);
    EMBER_CHECK_EQ(displacement_level_points(2), 640u);
}

EMBER_TEST(Displacement, ShapeSpansTheSurface)
{
    s_image.build(flat, 0.0f, 0.0f, 1.0f);
    const TangentFrame frame = cube_face_frame(CubeFace::PosZ);
    const DisplacedSurfaceDesc desc{ &s_image.image, frame, { 0.0f, 0.0f, 1.0f }, 1.0f };

    // Level 2: 16 quads a side, so a step of 2 / 16 along +x (u) and -y (v, down the image).
    const DisplacedShape shape = displaced_shape(desc, 0.25f, 2);
    EMBER_CHECK_EQ(shape.points, 17u);
    EMBER_CHECK_EQ(shape.quads, 2u);
    check_vec3(ember_ctx, shape.origin, { -1.0f, 1.0f, 1.0f });
    check_vec3(ember_ctx, shape.step_u, { 0.125f, 0.0f, 0.0f });
    check_vec3(ember_ctx, shape.step_v, { 0.0f, -0.125f, 0.0f });
    check_vec3(ember_ctx, shape.displace, { 0.0f, 0.0f, 0.25f });
    EMBER_CHECK_NEAR(shape.st_step, 1.0f / 16.0f, 1e-7f);

    // The far corner is the face's bottom right, ST (1, 1).
    const DisplacedVertex corner = displace_point(shape, s_image.image, 16, 16);
    check_vec3(ember_ctx, corner.position, { 1.0f, -1.0f, 1.0f });
    check_vec3(ember_ctx, corner.normal, { 0.0f, 0.0f, 1.0f });
    EMBER_CHECK_NEAR(corner.st.x, 1.0f, 1e-6f);
    EMBER_CHECK_NEAR(corner.st.y, 1.0f, 1e-6f);
}

EMBER_TEST(Displacement, RampMovesOutAndTiltsTheNormal)
{
    // Height u / 2 across the face: its slope 0.5 a side length. At height H the surface rises
    // H / 2 over the side 2e, so its normal is N - T * (H / 2e) * 0.5.
    s_image.build(ramp_u, 0.5f, 0.0f, 2.0f);
    const TangentFrame frame = cube_face_frame(CubeFace::PosZ);
    const DisplacedSurfaceDesc desc{ &s_image.image, frame, { 0.0f, 0.0f, 1.0f }, 1.0f };
    const f32 height = 0.4f;
    const DisplacedShape shape = displaced_shape(desc, height, 8);

    const DisplacedVertex v = displace_point(shape, s_image.image, 48, 10); // u = 0.75
    check_vec3(ember_ctx, v.position, { 0.5f, 1.0f - 20.0f / 64.0f, 1.0f + height * 0.375f }, 1e-4f);
    check_vec3(ember_ctx, v.normal, normalize(Vec3{ -height / 2.0f * 0.5f, 0.0f, 1.0f }), 1e-4f);

    // On the -x face, whose u runs along +z: the tilt follows the face's tangent.
    const TangentFrame side = cube_face_frame(CubeFace::NegX);
    const DisplacedShape other = displaced_shape({ &s_image.image, side, { -1.0f, 0.0f, 0.0f }, 1.0f }, height, 8);
    const DisplacedVertex w = displace_point(other, s_image.image, 48, 10);
    check_vec3(ember_ctx, w.normal, normalize(side.normal + side.tangent * (-height / 2.0f * 0.5f)), 1e-4f);
}

EMBER_TEST(Displacement, PointsAreFoundInTheirPatch)
{
    s_image.build(coded, 0.0f, 0.0f, 1.0f);
    for (const u32 i : { 0u, 7u, 8u, 9u, 63u, 64u })
    {
        for (const u32 j : { 0u, 8u, 31u, 64u })
        {
            const DisplacementPoint& p = displacement_point_at(s_image.image, 8, i, j);
            EMBER_CHECK_EQ(static_cast<u32>(p.height), i + 65u * j);
        }
    }

    // A patch's edge point is its neighbour's too, with the same value.
    const DisplacementPoint* const level = s_image.image.levels[3].data();
    const u32 stride = displacement_patch_stride(8);
    EMBER_CHECK_EQ(level[8].height, level[stride].height); // patch 0's last column, patch 1's first
}

EMBER_TEST(Displacement, MaterialScaleFoldsInTheWhiteVertex)
{
    const Color material = Color::opaque(240, 200, 160);
    const Vec3 lit = { 0.8f, 0.6f, 1.3f };
    const Vec4 scale = displaced_material_scale(material);
    const GsColor want = shade(lit, Color::opaque(255, 255, 255), material);

    const auto to_gs = [](f32 value)
    {
        return math::clamp(value, 0.0f, 255.0f) + 0.5f;
    };
    EMBER_CHECK_EQ(static_cast<u32>(to_gs(lit.x * scale.x)), static_cast<u32>(want.r));
    EMBER_CHECK_EQ(static_cast<u32>(to_gs(lit.y * scale.y)), static_cast<u32>(want.g));
    EMBER_CHECK_EQ(static_cast<u32>(to_gs(lit.z * scale.z)), static_cast<u32>(want.b));
    EMBER_CHECK_EQ(static_cast<u32>(to_gs(scale.w)), static_cast<u32>(want.a));
}

EMBER_TEST(Displacement, ReliefScaleFollowsTheHeight)
{
    s_image.build(flat, 0.0f, 0.0f, 1.0f);
    s_image.image.depth = 0.06f;
    EMBER_CHECK_NEAR(relief_scale(s_image.image, 0.12f, 1.0f), 1.0f, 1e-6f);
    EMBER_CHECK_NEAR(relief_scale(s_image.image, 0.06f, 1.0f), 0.5f, 1e-6f);
    EMBER_CHECK_NEAR(relief_scale(s_image.image, 0.12f, 2.0f), 0.5f, 1e-6f);
}

EMBER_TEST(PaletteLighting, ScaleReliefScalesTheSlopes)
{
    const Vec3 normals[] = { normalize(Vec3{ 0.3f, -0.2f, 1.0f }), { 0.0f, 0.0f, 1.0f } };
    Vec3 out[2];

    scale_relief(normals, 0.0f, out);
    check_vec3(ember_ctx, out[0], { 0.0f, 0.0f, 1.0f });

    scale_relief(normals, 1.0f, out);
    check_vec3(ember_ctx, out[0], normals[0]);
    check_vec3(ember_ctx, out[1], normals[1]);

    scale_relief(normals, 2.0f, out);
    check_vec3(ember_ctx, out[0], normalize(Vec3{ 0.6f, -0.4f, 1.0f }));
}
