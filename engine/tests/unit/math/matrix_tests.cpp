// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: matrix_tests.cpp
// Brief: Mat4: row-vector products, the builders, inverse_affine, look_at and each platform's
//        perspective convention (D-39).
// ================================================================================================

#include "ember/engine/tests/unit/math/math_test_support.hpp"

using namespace ember;
using math_tests::Random;

EMBER_TEST(MathMatrix, ProductsAndTransforms)
{
    const Mat4 move = translation(Vec3{ 1.0f, 2.0f, 3.0f });
    const Mat4 grow = scaling(Vec3{ 2.0f, 3.0f, 4.0f });
    const Vec3 p{ 1.0f, 1.0f, 1.0f };

    // a * b applies a first: scale, then move.
    EMBER_CHECK_VEC3_NEAR(transform_point(p, grow * move), (Vec3{ 3.0f, 5.0f, 7.0f }), 0.0f);
    EMBER_CHECK_VEC3_NEAR(transform_point(p, move * grow), (Vec3{ 4.0f, 9.0f, 16.0f }), 0.0f);
    EMBER_CHECK_VEC3_NEAR(transform_direction(p, grow * move), (Vec3{ 2.0f, 3.0f, 4.0f }), 0.0f);

    EMBER_CHECK_VEC4_NEAR(transform(Vec4{ 1.0f, 1.0f, 1.0f, 1.0f }, move), (Vec4{ 2.0f, 3.0f, 4.0f, 1.0f }), 0.0f);
    EMBER_CHECK_VEC4_NEAR(transform(Vec4{ 1.0f, 1.0f, 1.0f, 0.0f }, move), (Vec4{ 1.0f, 1.0f, 1.0f, 0.0f }), 0.0f);
    EMBER_CHECK_VEC4_NEAR(project(p, move), (Vec4{ 2.0f, 3.0f, 4.0f, 1.0f }), 0.0f);

    EMBER_CHECK_MAT4_NEAR(move * Mat4::identity(), move, 0.0f);
    EMBER_CHECK_MAT4_NEAR(Mat4::identity() * move, move, 0.0f);
    EMBER_CHECK_MAT4_NEAR(transpose(transpose(move)), move, 0.0f);
    EMBER_CHECK_EQ(transpose(move).rows[0].w, 1.0f);
}

EMBER_TEST(MathMatrix, Rotations)
{
    // Counter-clockwise looking down each axis.
    EMBER_CHECK_VEC3_NEAR(transform_direction(Vec3{ 1.0f, 0.0f, 0.0f }, rotation_z(math::kHalfPi)),
                          (Vec3{ 0.0f, 1.0f, 0.0f }), 1.0e-7f);
    EMBER_CHECK_VEC3_NEAR(transform_direction(Vec3{ 0.0f, 1.0f, 0.0f }, rotation_x(math::kHalfPi)),
                          (Vec3{ 0.0f, 0.0f, 1.0f }), 1.0e-7f);
    EMBER_CHECK_VEC3_NEAR(transform_direction(Vec3{ 0.0f, 0.0f, 1.0f }, rotation_y(math::kHalfPi)),
                          (Vec3{ 1.0f, 0.0f, 0.0f }), 1.0e-7f);

    // Rotations compose by adding angles.
    EMBER_CHECK_MAT4_NEAR(rotation_z(0.3f) * rotation_z(0.4f), rotation_z(0.7f), 3.0e-7f);
}

EMBER_TEST(MathMatrix, TrsAndInverse)
{
    Random random{ 0x7125u };

    for (u32 i = 0; i < 200; ++i)
    {
        const Vec3 t = random.vec3(-100.0f, 100.0f);
        const Quat r = random.rotation();
        const Vec3 s = random.vec3(0.25f, 4.0f);
        const Mat4 m = trs(t, r, s);

        // Scale, then rotate, then translate. Errors scale with the translation (up to 100).
        EMBER_CHECK_MAT4_NEAR(m, scaling(s) * to_mat4(r) * translation(t), 4.0e-5f);

        const Mat4 inverse = inverse_affine(m);
        EMBER_CHECK_MAT4_NEAR(inverse * m, Mat4::identity(), 1.0e-4f);
        EMBER_CHECK_MAT4_NEAR(m * inverse, Mat4::identity(), 1.0e-4f);

        const Vec3 p = random.vec3(-10.0f, 10.0f);
        EMBER_CHECK_VEC3_NEAR(transform_point(transform_point(p, m), inverse), p, 2.0e-4f);
    }
}

EMBER_TEST(MathMatrix, LookAt)
{
    const Vec3 eye{ 3.0f, 4.0f, 5.0f };
    const Vec3 target{ 3.0f, 4.0f, -5.0f };
    const Mat4 view = look_at(eye, target, Vec3{ 0.0f, 1.0f, 0.0f });

    // The eye goes to the origin and the target straight down -z.
    EMBER_CHECK_VEC3_NEAR(transform_point(eye, view), (Vec3{ 0.0f, 0.0f, 0.0f }), 1.0e-6f);
    EMBER_CHECK_VEC3_NEAR(transform_point(target, view), (Vec3{ 0.0f, 0.0f, -10.0f }), 1.0e-5f);

    // Up stays up and right is +x.
    EMBER_CHECK_VEC3_NEAR(transform_point(eye + Vec3{ 0.0f, 1.0f, 0.0f }, view), (Vec3{ 0.0f, 1.0f, 0.0f }), 1.0e-6f);
    EMBER_CHECK_VEC3_NEAR(transform_point(eye + Vec3{ 1.0f, 0.0f, 0.0f }, view), (Vec3{ 1.0f, 0.0f, 0.0f }), 1.0e-6f);

    // From an arbitrary direction, the target is still on -z.
    const Vec3 other_eye{ -7.0f, 2.0f, 9.0f };
    const Mat4 other = look_at(other_eye, target, Vec3{ 0.0f, 1.0f, 0.0f });
    const Vec3 seen = transform_point(target, other);
    EMBER_CHECK_NEAR(seen.x, 0.0f, 1.0e-5f);
    EMBER_CHECK_NEAR(seen.y, 0.0f, 1.0e-5f);
    EMBER_CHECK_NEAR(seen.z, -distance(other_eye, target), 1.0e-5f);
}

EMBER_TEST(MathMatrix, PerspectiveConvention)
{
    const f32 near_z = 0.5f;
    const f32 far_z = 100.0f;
    const Mat4 projection = perspective(math::deg_to_rad(90.0f), 2.0f, near_z, far_z);

    const auto ndc = [&](const Vec3& p)
    {
        const Vec4 clip = project(p, projection);
        return Vec3{ clip.x / clip.w, clip.y / clip.w, clip.z / clip.w };
    };

    // Larger depth = closer on both platforms.
#if EMBER_PLATFORM_PS2
    constexpr f32 kFarDepth = -1.0f;
#else  // EMBER_PLATFORM_PS2
    constexpr f32 kFarDepth = 0.0f;
#endif // EMBER_PLATFORM_PS2

    EMBER_CHECK_NEAR(ndc(Vec3{ 0.0f, 0.0f, -near_z }).z, 1.0f, 1.0e-6f);
    EMBER_CHECK_NEAR(ndc(Vec3{ 0.0f, 0.0f, -far_z }).z, kFarDepth, 1.0e-5f);
    EMBER_CHECK(ndc(Vec3{ 0.0f, 0.0f, -10.0f }).z < ndc(Vec3{ 0.0f, 0.0f, -2.0f }).z);

    // A 90 degree field of view: the top edge at y = -z, the right edge at x = -z * aspect.
    // NDC +y points down the screen, so up in view space is -1.
    EMBER_CHECK_NEAR(ndc(Vec3{ 0.0f, 4.0f, -4.0f }).y, -1.0f, 1.0e-6f);
    EMBER_CHECK_NEAR(ndc(Vec3{ 8.0f, 0.0f, -4.0f }).x, 1.0f, 1.0e-6f);
    EMBER_CHECK_NEAR(project(Vec3{ 0.0f, 0.0f, -4.0f }, projection).w, 4.0f, 0.0f);
}
