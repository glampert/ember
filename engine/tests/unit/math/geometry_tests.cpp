// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: geometry_tests.cpp
// Brief: Bounds, planes, frustum extraction and culling (VU0 for boxes on the PS2), and the
//        back-face test.
// ================================================================================================

#include "ember/engine/tests/unit/math/math_test_support.hpp"

using namespace ember;
using math_tests::Random;

namespace
{

// A camera at the origin looking down -z, 90 degrees vertically, square, near 1, far 100.
Frustum test_frustum()
{
    return extract_frustum(perspective(math::kHalfPi, 1.0f, 1.0f, 100.0f));
}

Aabb box_at(const Vec3& center, f32 half_size)
{
    const Vec3 half{ half_size, half_size, half_size };
    return Aabb{ center - half, center + half };
}

} // namespace

EMBER_TEST(MathGeometry, AabbOperations)
{
    Aabb box = Aabb::empty();
    EMBER_CHECK(!contains(box, Vec3{ 0.0f, 0.0f, 0.0f }));
    expand(&box, Vec3{ 1.0f, -2.0f, 3.0f });
    expand(&box, Vec3{ -1.0f, 2.0f, 0.0f });
    EMBER_CHECK_VEC3_NEAR(box.min, (Vec3{ -1.0f, -2.0f, 0.0f }), 0.0f);
    EMBER_CHECK_VEC3_NEAR(box.max, (Vec3{ 1.0f, 2.0f, 3.0f }), 0.0f);
    EMBER_CHECK_VEC3_NEAR(center(box), (Vec3{ 0.0f, 0.0f, 1.5f }), 0.0f);
    EMBER_CHECK_VEC3_NEAR(extents(box), (Vec3{ 1.0f, 2.0f, 1.5f }), 0.0f);
    EMBER_CHECK(contains(box, Vec3{ 1.0f, 2.0f, 3.0f }));
    EMBER_CHECK(!contains(box, Vec3{ 1.0f, 2.0f, 3.5f }));

    const Aabb other = box_at(Vec3{ 2.0f, 0.0f, 0.0f }, 1.0f);
    EMBER_CHECK(overlaps(box, other)); // Touching faces count.
    EMBER_CHECK(!overlaps(box, box_at(Vec3{ 3.5f, 0.0f, 0.0f }, 1.0f)));
    const Aabb both = merge(box, other);
    EMBER_CHECK_VEC3_NEAR(both.max, (Vec3{ 3.0f, 2.0f, 3.0f }), 0.0f);

    const Sphere sphere{ { 0.0f, 0.0f, 0.0f }, 2.0f };
    EMBER_CHECK(contains(sphere, Vec3{ 0.0f, 2.0f, 0.0f }));
    EMBER_CHECK(!contains(sphere, Vec3{ 2.0f, 2.0f, 0.0f }));
    EMBER_CHECK(overlaps(sphere, Sphere{ { 3.0f, 0.0f, 0.0f }, 1.0f }));
    EMBER_CHECK(!overlaps(sphere, Sphere{ { 3.5f, 0.0f, 0.0f }, 1.0f }));
}

EMBER_TEST(MathGeometry, TransformAabbContainsCorners)
{
    Random random{ 0xAABBu };

    for (u32 i = 0; i < 200; ++i)
    {
        const Vec3 low = random.vec3(-10.0f, 0.0f);
        const Aabb box{ low, low + random.vec3(0.1f, 10.0f) };
        const Mat4 m = trs(random.vec3(-50.0f, 50.0f), random.rotation(), random.vec3(0.5f, 3.0f));
        const Aabb moved = transform_aabb(box, m);

        Aabb corners = Aabb::empty();
        for (u32 corner = 0; corner < 8; ++corner)
        {
            const Vec3 p{ (corner & 1) != 0 ? box.max.x : box.min.x, (corner & 2) != 0 ? box.max.y : box.min.y,
                          (corner & 4) != 0 ? box.max.z : box.min.z };
            expand(&corners, transform_point(p, m));
        }

        // Arvo's box is the tight box around the transformed corners.
        EMBER_CHECK_VEC3_NEAR(moved.min, corners.min, 1.0e-4f);
        EMBER_CHECK_VEC3_NEAR(moved.max, corners.max, 1.0e-4f);
    }

    const Aabb box = box_at(Vec3{ 0.0f, 0.0f, 0.0f }, 1.0f);
    const Aabb moved = transform_aabb(box, translation(Vec3{ 5.0f, 0.0f, 0.0f }));
    EMBER_CHECK_VEC3_NEAR(moved.min, (Vec3{ 4.0f, -1.0f, -1.0f }), 0.0f);
}

EMBER_TEST(MathGeometry, Planes)
{
    // Counter-clockwise seen from +z: the plane faces +z.
    const Plane plane = plane_from_points(Vec3{ 0.0f, 0.0f, 2.0f }, Vec3{ 1.0f, 0.0f, 2.0f }, Vec3{ 0.0f, 1.0f, 2.0f });
    EMBER_CHECK_VEC3_NEAR(plane.normal, (Vec3{ 0.0f, 0.0f, 1.0f }), 0.0f);
    EMBER_CHECK_EQ(signed_distance(plane, Vec3{ 5.0f, 5.0f, 5.0f }), 3.0f);
    EMBER_CHECK_EQ(signed_distance(plane, Vec3{ 0.0f, 0.0f, 0.0f }), -2.0f);

    const Plane tilted = plane_from_point_normal(Vec3{ 1.0f, 1.0f, 1.0f }, Vec3{ 0.0f, 3.0f, 4.0f });
    EMBER_CHECK_NEAR(length(tilted.normal), 1.0f, 3.0e-7f); // rsqrt.s and truncation: 2 ulps on the EE
    EMBER_CHECK_NEAR(signed_distance(tilted, Vec3{ 1.0f, 1.0f, 1.0f }), 0.0f, 1.0e-6f);
}

EMBER_TEST(MathGeometry, FrustumPlanes)
{
    const Frustum frustum = test_frustum();

    for (u32 i = 0; i < kFrustumPlaneCount; ++i)
    {
        const Plane plane = frustum_plane(frustum, static_cast<FrustumPlane>(i));
        EMBER_CHECK_NEAR(length(plane.normal), 1.0f, 1.0e-6f);
        EMBER_CHECK(signed_distance(plane, Vec3{ 0.0f, 0.0f, -10.0f }) > 0.0f); // On the view axis: inside.
    }

    // The padding planes always pass.
    EMBER_CHECK_EQ(frustum.nx[1].z, 0.0f);
    EMBER_CHECK_EQ(frustum.d[1].w, 1.0f);

    // Near and far sit at their distances.
    EMBER_CHECK_NEAR(signed_distance(frustum_plane(frustum, FrustumPlane::Near), Vec3{ 0.0f, 0.0f, -1.0f }), 0.0f,
                     1.0e-5f);
    EMBER_CHECK_NEAR(signed_distance(frustum_plane(frustum, FrustumPlane::Far), Vec3{ 0.0f, 0.0f, -100.0f }), 0.0f,
                     1.0e-3f);
    EMBER_CHECK_NEAR(signed_distance(frustum_plane(frustum, FrustumPlane::Left), Vec3{ -10.0f, 0.0f, -10.0f }), 0.0f,
                     1.0e-5f);
}

EMBER_TEST(MathGeometry, FrustumCull)
{
    const Frustum frustum = test_frustum();

    // Inside, and straddling each plane: kept.
    EMBER_CHECK(!frustum_cull(frustum, box_at(Vec3{ 0.0f, 0.0f, -10.0f }, 1.0f)));
    EMBER_CHECK(!frustum_cull(frustum, box_at(Vec3{ 0.0f, 0.0f, -1.0f }, 0.5f)));    // near
    EMBER_CHECK(!frustum_cull(frustum, box_at(Vec3{ 0.0f, 0.0f, -100.0f }, 0.5f)));  // far
    EMBER_CHECK(!frustum_cull(frustum, box_at(Vec3{ -10.0f, 0.0f, -10.0f }, 0.5f))); // left
    EMBER_CHECK(!frustum_cull(frustum, box_at(Vec3{ 10.0f, 0.0f, -10.0f }, 0.5f)));  // right
    EMBER_CHECK(!frustum_cull(frustum, box_at(Vec3{ 0.0f, -10.0f, -10.0f }, 0.5f))); // bottom
    EMBER_CHECK(!frustum_cull(frustum, box_at(Vec3{ 0.0f, 10.0f, -10.0f }, 0.5f)));  // top
    EMBER_CHECK(!frustum_cull(frustum, box_at(Vec3{ 0.0f, 0.0f, 0.0f }, 50.0f)));    // around everything

    // Outside each plane: culled. (At z = -11 the side planes are at +-11, so a box must clear that.)
    EMBER_CHECK(frustum_cull(frustum, box_at(Vec3{ -13.0f, 0.0f, -10.0f }, 1.0f)));
    EMBER_CHECK(frustum_cull(frustum, box_at(Vec3{ 13.0f, 0.0f, -10.0f }, 1.0f)));
    EMBER_CHECK(frustum_cull(frustum, box_at(Vec3{ 0.0f, -13.0f, -10.0f }, 1.0f)));
    EMBER_CHECK(frustum_cull(frustum, box_at(Vec3{ 0.0f, 13.0f, -10.0f }, 1.0f)));
    EMBER_CHECK(!frustum_cull(frustum, box_at(Vec3{ -11.9f, 0.0f, -10.0f }, 1.0f))); // touches at z = -11
    EMBER_CHECK(frustum_cull(frustum, box_at(Vec3{ 0.0f, 0.0f, 5.0f }, 1.0f)));      // behind the camera
    EMBER_CHECK(frustum_cull(frustum, box_at(Vec3{ 0.0f, 0.0f, -0.25f }, 0.5f)));    // before near
    EMBER_CHECK(frustum_cull(frustum, box_at(Vec3{ 0.0f, 0.0f, -110.0f }, 1.0f)));   // past far

    // Spheres, the same.
    EMBER_CHECK(!frustum_cull(frustum, Sphere{ { 0.0f, 0.0f, -10.0f }, 1.0f }));
    EMBER_CHECK(!frustum_cull(frustum, Sphere{ { -10.5f, 0.0f, -10.0f }, 1.0f }));
    EMBER_CHECK(frustum_cull(frustum, Sphere{ { -12.0f, 0.0f, -10.0f }, 1.0f })); // 1.41 from the plane
    EMBER_CHECK(frustum_cull(frustum, Sphere{ { 0.0f, 0.0f, 5.0f }, 1.0f }));
    EMBER_CHECK(frustum_cull(frustum, Sphere{ { 0.0f, 0.0f, -102.0f }, 1.0f }));
}

EMBER_TEST(MathGeometry, FrustumCullMatchesCorners)
{
    // A box is outside exactly when all eight corners are behind one plane.
    Random random{ 0xC0E4u };
    u32 culled = 0;

    for (u32 i = 0; i < 2000; ++i)
    {
        const Mat4 view = look_at(random.vec3(-20.0f, 20.0f), random.vec3(-5.0f, 5.0f), Vec3{ 0.0f, 1.0f, 0.0f });
        const Frustum frustum = extract_frustum(view * perspective(random.uniform(0.5f, 2.0f), 1.5f, 0.5f, 60.0f));
        const Vec3 low = random.vec3(-80.0f, 80.0f);
        const Aabb box{ low, low + random.vec3(0.0f, 20.0f) };

        bool behind_one = false;
        bool near_a_plane = false;

        for (u32 p = 0; p < kFrustumPlaneCount; ++p)
        {
            const Plane plane = frustum_plane(frustum, static_cast<FrustumPlane>(p));
            f32 farthest = -math::kFloatMax;

            for (u32 corner = 0; corner < 8; ++corner)
            {
                const Vec3 point{ (corner & 1) != 0 ? box.max.x : box.min.x, (corner & 2) != 0 ? box.max.y : box.min.y,
                                  (corner & 4) != 0 ? box.max.z : box.min.z };
                farthest = math::max(farthest, signed_distance(plane, point));
            }

            behind_one = behind_one || farthest < 0.0f;
            near_a_plane = near_a_plane || math::abs(farthest) < 1.0e-3f; // Rounding may decide these.
        }

        if (!near_a_plane)
        {
            EMBER_CHECK_EQ(frustum_cull(frustum, box), behind_one);
        }

        culled += behind_one ? 1u : 0u;
    }

    EMBER_CHECK(culled > 200 && culled < 1800); // Both verdicts were exercised.
}

EMBER_TEST(MathGeometry, FrustumCullFromMovedCamera)
{
    // The same scene seen through a moved camera: world-space boxes against the world frustum.
    const Mat4 view = look_at(Vec3{ 10.0f, 5.0f, 10.0f }, Vec3{ 0.0f, 0.0f, 0.0f }, Vec3{ 0.0f, 1.0f, 0.0f });
    const Frustum frustum = extract_frustum(view * perspective(math::kHalfPi, 1.0f, 1.0f, 100.0f));

    EMBER_CHECK(!frustum_cull(frustum, box_at(Vec3{ 0.0f, 0.0f, 0.0f }, 1.0f)));
    EMBER_CHECK(frustum_cull(frustum, box_at(Vec3{ 30.0f, 15.0f, 30.0f }, 1.0f))); // behind the camera
    EMBER_CHECK(frustum_cull(frustum, box_at(Vec3{ -100.0f, 0.0f, 100.0f }, 1.0f)));
}

EMBER_TEST(MathGeometry, BackFaces)
{
    const Vec4 eye{ 0.0f, 0.0f, 10.0f, 1.0f };
    const Vec4 a{ 0.0f, 0.0f, 0.0f, 1.0f };
    const Vec4 b{ 1.0f, 0.0f, 0.0f, 1.0f };
    const Vec4 c{ 0.0f, 1.0f, 0.0f, 1.0f };

    // Clockwise as seen from the eye is the front face.
    EMBER_CHECK(!cull_back_facing(eye, a, c, b));
    EMBER_CHECK(cull_back_facing(eye, a, b, c));

    // Edge-on counts as a back face.
    EMBER_CHECK(cull_back_facing(Vec4{ 5.0f, 5.0f, 0.0f, 1.0f }, a, b, c));
}
