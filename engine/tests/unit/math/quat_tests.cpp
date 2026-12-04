// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: quat_tests.cpp
// Brief: Quaternions: the multiply order matches matrices (a * b applies a first), rotate agrees
//        with to_mat4, and slerp/nlerp hit their ends along the shorter arc.
// ================================================================================================

#include "ember/engine/tests/unit/math/math_test_support.hpp"

using namespace ember;
using math_tests::Random;

namespace
{

bool quat_near(const Quat& a, const Quat& b, f32 epsilon)
{
    // q and -q are the same rotation.
    const f32 sign = dot(a, b) < 0.0f ? -1.0f : 1.0f;
    return math::abs(a.x - b.x * sign) <= epsilon && math::abs(a.y - b.y * sign) <= epsilon &&
           math::abs(a.z - b.z * sign) <= epsilon && math::abs(a.w - b.w * sign) <= epsilon;
}

} // namespace

EMBER_TEST(MathQuat, Indexing)
{
    Quat q{ 1.0f, 2.0f, 3.0f, 4.0f };
    EMBER_CHECK_EQ(q[0], 1.0f);
    EMBER_CHECK_EQ(q[1], 2.0f);
    EMBER_CHECK_EQ(q[2], 3.0f);
    EMBER_CHECK_EQ(q[3], 4.0f);
    q[3] = 5.0f;
    EMBER_CHECK_EQ(q.w, 5.0f);

    static_assert(Quat::identity()[3] == 1.0f); // Constant evaluation picks components by name.
}

EMBER_TEST(MathQuat, AxisAngleMatchesRotationMatrices)
{
    const f32 angle = 0.7f;
    EMBER_CHECK_MAT4_NEAR(to_mat4(from_axis_angle(Vec3{ 1.0f, 0.0f, 0.0f }, angle)), rotation_x(angle), 4.0e-7f);
    EMBER_CHECK_MAT4_NEAR(to_mat4(from_axis_angle(Vec3{ 0.0f, 1.0f, 0.0f }, angle)), rotation_y(angle), 4.0e-7f);
    EMBER_CHECK_MAT4_NEAR(to_mat4(from_axis_angle(Vec3{ 0.0f, 0.0f, 1.0f }, angle)), rotation_z(angle), 4.0e-7f);

    // A quarter turn about +z takes +x to +y (counter-clockwise, right-handed).
    const Quat quarter = from_axis_angle(Vec3{ 0.0f, 0.0f, 1.0f }, math::kHalfPi);
    EMBER_CHECK_VEC3_NEAR(rotate(quarter, Vec3{ 1.0f, 0.0f, 0.0f }), (Vec3{ 0.0f, 1.0f, 0.0f }), 3.0e-7f);
    EMBER_CHECK_MAT4_NEAR(to_mat4(Quat::identity()), Mat4::identity(), 0.0f);
}

EMBER_TEST(MathQuat, OrderMatchesMatrices)
{
    Random random{ 0x0DE4u };

    for (u32 i = 0; i < 200; ++i)
    {
        const Quat a = random.rotation();
        const Quat b = random.rotation();
        const Vec3 v = random.vec3(-5.0f, 5.0f);

        // a, then b, both ways.
        EMBER_CHECK_MAT4_NEAR(to_mat4(a * b), to_mat4(a) * to_mat4(b), 1.0e-6f);
        EMBER_CHECK_VEC3_NEAR(rotate(a * b, v), rotate(b, rotate(a, v)), 1.0e-5f);

        // rotate agrees with the matrix, for row vectors.
        EMBER_CHECK_VEC3_NEAR(rotate(a, v), transform_direction(v, to_mat4(a)), 1.0e-5f);

        // Unit length is kept, and the conjugate undoes the rotation.
        EMBER_CHECK_NEAR(dot(a * b, a * b), 1.0f, 1.0e-6f);
        EMBER_CHECK(quat_near(a * conjugate(a), Quat::identity(), 1.0e-6f));
        EMBER_CHECK_VEC3_NEAR(rotate(conjugate(a), rotate(a, v)), v, 1.0e-5f);
    }
}

EMBER_TEST(MathQuat, Interpolation)
{
    Random random{ 0x51E4Bu };

    for (u32 i = 0; i < 200; ++i)
    {
        const Quat a = random.rotation();
        const Quat b = random.rotation();

        EMBER_CHECK(quat_near(slerp(a, b, 0.0f), a, 1.0e-6f));
        EMBER_CHECK(quat_near(slerp(a, b, 1.0f), b, 2.0e-6f));
        EMBER_CHECK(quat_near(nlerp(a, b, 0.0f), a, 1.0e-6f));
        EMBER_CHECK(quat_near(nlerp(a, b, 1.0f), b, 1.0e-6f));

        // Constant speed: the midpoint is equally far from both ends.
        const Quat middle = slerp(a, b, 0.5f);
        EMBER_CHECK_NEAR(math::abs(dot(middle, a)), math::abs(dot(middle, b)), 2.0e-6f);
        EMBER_CHECK_NEAR(dot(middle, middle), 1.0f, 2.0e-6f);

        // The shorter arc either way round: -b is the same rotation as b.
        const Quat negative_b{ -b.x, -b.y, -b.z, -b.w };
        EMBER_CHECK(quat_near(slerp(a, negative_b, 0.3f), slerp(a, b, 0.3f), 2.0e-6f));
    }

    // Nearly equal rotations take the nlerp path and stay normalized.
    const Quat a = from_axis_angle(Vec3{ 0.0f, 1.0f, 0.0f }, 0.5f);
    const Quat b = from_axis_angle(Vec3{ 0.0f, 1.0f, 0.0f }, 0.5001f);
    EMBER_CHECK_NEAR(dot(slerp(a, b, 0.5f), slerp(a, b, 0.5f)), 1.0f, 1.0e-6f);
    EMBER_CHECK(quat_near(slerp(a, b, 0.5f), from_axis_angle(Vec3{ 0.0f, 1.0f, 0.0f }, 0.50005f), 1.0e-6f));
}
