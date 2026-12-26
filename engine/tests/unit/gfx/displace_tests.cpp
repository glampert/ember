// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: displace_tests.cpp
// Brief: Displace's EE side (ps2/gfx/vu/displace.hpp), host-safe: the shape and patch qwords, how
//        a patch is judged (culled, strips, triangles) on its bounds, and the passes' PRIM.
// ================================================================================================

#include "ember/engine/math/matrix.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"
#include "ember/engine/ps2/gfx/vu/displace.hpp"
#include "ember/engine/renderer/displacement.hpp"
#include "ember/engine/test/test.hpp"
#include "ember/engine/tests/unit/renderer/displacement_fixture.hpp"

using namespace ember;
using namespace ember::gfx;

namespace
{

static test_fixtures::TestDisplacement s_image;

f32 flat(f32 /*u*/, f32 /*v*/)
{
    return 0.0f;
}

// A surface facing the camera (+z) at `centre`, half extent 1.
renderer::DisplacedSurfaceDesc facing_camera(const Vec3& centre)
{
    const renderer::TangentFrame frame = { { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };
    return { &s_image.image, frame, centre, 1.0f };
}

// The camera at the origin looking down -z, 90 degrees vertically, as the VU tests' (no guard band
// scale: the judgement's clip_scale is 1).
Mat4 view_projection()
{
    return perspective(1.57079632f, 640.0f / 448.0f, 1.0f, 100.0f);
}

constexpr f32 kNoScale[3] = { 1.0f, 1.0f, 1.0f };

} // namespace

EMBER_TEST(DisplaceHead, ShapeAndPatchQwords)
{
    s_image.build(flat, 0.0f, 0.0f, 1.0f);
    const renderer::DisplacedShape shape = renderer::displaced_shape(facing_camera({ 0.0f, 0.0f, -4.0f }), 0.2f, 4);

    vu::DisplaceShape out;
    vu::set_displace_shape(out, shape);
    EMBER_CHECK_NEAR(out.displace.z, 0.2f, 1e-6f);
    EMBER_CHECK_NEAR(out.step_u.x, 2.0f / 32.0f, 1e-6f);
    EMBER_CHECK_NEAR(out.step_v.y, -2.0f / 32.0f, 1e-6f);
    EMBER_CHECK_NEAR(out.st_step_u.x, 1.0f / 32.0f, 1e-7f);
    EMBER_CHECK_EQ(out.st_step_u.y, 0.0f);
    EMBER_CHECK_EQ(out.st_step_v.x, 0.0f);
    EMBER_CHECK_NEAR(out.st_step_v.y, 1.0f / 32.0f, 1e-7f);

    // Patch (3, 5): 4 quads a patch, so its first point is grid (12, 20).
    vu::DisplacePatch patch;
    vu::set_displace_patch(patch, shape, 3, 5, true);
    EMBER_CHECK_NEAR(patch.origin[0], -1.0f + 12.0f * 2.0f / 32.0f, 1e-6f);
    EMBER_CHECK_NEAR(patch.origin[1], 1.0f - 20.0f * 2.0f / 32.0f, 1e-6f);
    EMBER_CHECK_NEAR(patch.origin[2], -4.0f, 1e-6f);
    EMBER_CHECK_NEAR(patch.st[0], 12.0f / 32.0f, 1e-6f);
    EMBER_CHECK_NEAR(patch.st[1], 20.0f / 32.0f, 1e-6f);
    EMBER_CHECK_EQ(patch.side, 5);
    EMBER_CHECK_EQ(patch.count, 25);
    EMBER_CHECK_EQ(patch.list, 1);

    vu::set_displace_patch(patch, shape, 0, 0, false);
    EMBER_CHECK_EQ(patch.list, 0);

    // The finest patch's batch fits its double-buffer half by its last write.
    EMBER_CHECK(vu::displace_batch_qwords(8) <= vu::kInputHalfQwords);
    EMBER_CHECK_EQ(vu::displace_batch_qwords(8), 53u + 81u + 72u);
}

EMBER_TEST(DisplaceHead, PatchesAreJudgedOnTheirBounds)
{
    s_image.build(flat, 0.0f, 0.0f, 1.0f);
    const Mat4 vp = view_projection();

    // In front of the camera and small on screen: every patch inside, sent as strips.
    const renderer::DisplacedShape ahead = renderer::displaced_shape(facing_camera({ 0.0f, 0.0f, -6.0f }), 0.3f, 8);
    for (u32 py = 0; py < renderer::kDisplacementPatches; ++py)
    {
        for (u32 px = 0; px < renderer::kDisplacementPatches; ++px)
        {
            EMBER_CHECK(vu::classify_patch(vp, kNoScale, ahead, px, py) == vu::PatchSend::Strips);
        }
    }

    // Behind the camera: culled.
    const renderer::DisplacedShape behind = renderer::displaced_shape(facing_camera({ 0.0f, 0.0f, 6.0f }), 0.3f, 8);
    EMBER_CHECK(vu::classify_patch(vp, kNoScale, behind, 3, 3) == vu::PatchSend::Culled);

    // Across the near plane (1): a surface 1.1 away whose height reaches 0.2 nearer.
    const renderer::DisplacedShape near = renderer::displaced_shape(facing_camera({ 0.0f, 0.0f, -1.1f }), 0.2f, 8);
    EMBER_CHECK(vu::classify_patch(vp, kNoScale, near, 3, 3) == vu::PatchSend::Triangles);

    // Across the screen's right edge (x = 6 / 0.7, about 8.57, at this depth), from x = 8.4 to
    // 10.4: its rightmost patch (10.15 to 10.4) is wholly past it, culled; its leftmost (8.4 to
    // 8.65) straddles it, sent as triangles.
    const renderer::DisplacedShape right = renderer::displaced_shape(facing_camera({ 9.4f, 0.0f, -6.0f }), 0.0f, 8);
    EMBER_CHECK(vu::classify_patch(vp, kNoScale, right, 7, 3) == vu::PatchSend::Culled);
    EMBER_CHECK(vu::classify_patch(vp, kNoScale, right, 0, 3) == vu::PatchSend::Triangles);
}

EMBER_TEST(DisplaceHead, PrimFollowsHowThePatchIsSent)
{
    const auto prim = [](gs::PrimType type, bool textured, bool blend)
    {
        return gs::prim({ .type = type,
                          .shading = gs::Shading::Gouraud,
                          .textured = textured,
                          .blend = blend,
                          .coords = gs::TexCoords::Stq });
    };
    using renderer::PassBlend;
    EMBER_CHECK_EQ(vu::displace_prim(true, PassBlend::Opaque, vu::PatchSend::Strips, false),
                   prim(gs::PrimType::TriangleStrip, true, false));
    EMBER_CHECK_EQ(vu::displace_prim(true, PassBlend::Add, vu::PatchSend::Triangles, false),
                   prim(gs::PrimType::Triangle, true, true));
    EMBER_CHECK_EQ(vu::displace_prim(false, PassBlend::Opaque, vu::PatchSend::Strips, true),
                   prim(gs::PrimType::LineStrip, false, false));
    EMBER_CHECK_EQ(vu::displace_prim(false, PassBlend::Opaque, vu::PatchSend::Triangles, true),
                   prim(gs::PrimType::LineStrip, false, false));
}
