// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: vector_tests.cpp
// Brief: Vec2/Vec3/Vec4 algebra, indexing and the lerps (VU0 on the PS2). Operands go through
//        opaque() so the operations run on the target instead of folding at compile time.
// ================================================================================================

#include "ember/engine/tests/unit/math/math_test_support.hpp"

using namespace ember;
using math_tests::opaque;
using math_tests::Random;

EMBER_TEST(MathVector, Vec3Algebra)
{
    const Vec3 a = opaque(Vec3{ 1.0f, 2.0f, 3.0f });
    const Vec3 b = opaque(Vec3{ -4.0f, 0.5f, 2.0f });

    EMBER_CHECK_VEC3_NEAR(a + b, (Vec3{ -3.0f, 2.5f, 5.0f }), 0.0f);
    EMBER_CHECK_VEC3_NEAR(a - b, (Vec3{ 5.0f, 1.5f, 1.0f }), 0.0f);
    EMBER_CHECK_VEC3_NEAR(-a, (Vec3{ -1.0f, -2.0f, -3.0f }), 0.0f);
    EMBER_CHECK_VEC3_NEAR(a * 2.0f, (Vec3{ 2.0f, 4.0f, 6.0f }), 0.0f);
    EMBER_CHECK_VEC3_NEAR(2.0f * a, (Vec3{ 2.0f, 4.0f, 6.0f }), 0.0f);
    EMBER_CHECK_VEC3_NEAR(a * b, (Vec3{ -4.0f, 1.0f, 6.0f }), 0.0f);
    EMBER_CHECK_VEC3_NEAR(a / 2.0f, (Vec3{ 0.5f, 1.0f, 1.5f }), 0.0f);
    EMBER_CHECK_EQ(dot(a, b), 3.0f);
    EMBER_CHECK_EQ(length_squared(a), 14.0f);
    EMBER_CHECK_EQ(length(Vec3{ 3.0f, 0.0f, 4.0f }), 5.0f);
    EMBER_CHECK_EQ(distance(Vec3{ 1.0f, 1.0f, 1.0f }, Vec3{ 1.0f, 4.0f, 5.0f }), 5.0f);
    EMBER_CHECK_VEC3_NEAR(min(a, b), (Vec3{ -4.0f, 0.5f, 2.0f }), 0.0f);
    EMBER_CHECK_VEC3_NEAR(max(a, b), (Vec3{ 1.0f, 2.0f, 3.0f }), 0.0f);
    EMBER_CHECK_VEC3_NEAR(abs(b), (Vec3{ 4.0f, 0.5f, 2.0f }), 0.0f);

    Vec3 c = a;
    c += b;
    c -= a;
    c *= 2.0f;
    EMBER_CHECK_VEC3_NEAR(c, b * 2.0f, 0.0f);

    // Right-handed.
    EMBER_CHECK_VEC3_NEAR(cross(Vec3{ 1.0f, 0.0f, 0.0f }, Vec3{ 0.0f, 1.0f, 0.0f }), (Vec3{ 0.0f, 0.0f, 1.0f }), 0.0f);
    EMBER_CHECK_VEC3_NEAR(cross(Vec3{ 0.0f, 1.0f, 0.0f }, Vec3{ 0.0f, 0.0f, 1.0f }), (Vec3{ 1.0f, 0.0f, 0.0f }), 0.0f);
}

EMBER_TEST(MathVector, CrossAndNormalize)
{
    Random random{ 0xC055u };

    for (u32 i = 0; i < 500; ++i)
    {
        const Vec3 a = random.vec3(-10.0f, 10.0f);
        const Vec3 b = random.vec3(-10.0f, 10.0f);
        const Vec3 n = cross(a, b);
        const f32 scale = length(a) * length(b);
        EMBER_CHECK_NEAR(dot(n, a) / (scale * length(a) + 1.0f), 0.0f, 1.0e-5f);
        EMBER_CHECK_NEAR(dot(n, b) / (scale * length(b) + 1.0f), 0.0f, 1.0e-5f);

        const Vec3 unit = normalize(a);
        EMBER_CHECK_NEAR(length(unit), 1.0f, 3.0e-7f);
        EMBER_CHECK(dot(unit, a) > 0.0f);
    }
}

EMBER_TEST(MathVector, Indexing)
{
    Vec3 v{ 1.0f, 2.0f, 3.0f };
    EMBER_CHECK_EQ(v[0], 1.0f);
    EMBER_CHECK_EQ(v[1], 2.0f);
    EMBER_CHECK_EQ(v[2], 3.0f);
    v[1] = 5.0f;
    EMBER_CHECK_EQ(v.y, 5.0f);

    Vec2 u{ 1.0f, 2.0f };
    EMBER_CHECK_EQ(u[0], 1.0f);
    EMBER_CHECK_EQ(u[1], 2.0f);
    u[1] = 6.0f;
    EMBER_CHECK_EQ(u.y, 6.0f);

    Vec4 w{ 1.0f, 2.0f, 3.0f, 4.0f };
    EMBER_CHECK_EQ(w[3], 4.0f);
    w[0] = 9.0f;
    EMBER_CHECK_EQ(w.x, 9.0f);

    // Through const references, at run time.
    const Vec2& const_u = u;
    const Vec4& const_w = w;
    const Quat q = opaque(Quat{ 0.5f, -0.5f, 0.25f, 1.0f });
    EMBER_CHECK_EQ(const_u[0], 1.0f);
    EMBER_CHECK_EQ(const_w[1], 2.0f);
    EMBER_CHECK_EQ(q[0], 0.5f);
    EMBER_CHECK_EQ(q[3], 1.0f);

    // Constant evaluation picks components by name.
    constexpr Vec3 kConstant{ 7.0f, 8.0f, 9.0f };
    static_assert(kConstant[2] == 9.0f);
    constexpr Vec2 kConstant2{ 7.0f, 8.0f };
    static_assert(kConstant2[1] == 8.0f);
}

EMBER_TEST(MathVector, Vec4AndVec2)
{
    const Vec4 a = opaque(Vec4{ 1.0f, 2.0f, 3.0f, 4.0f });
    const Vec4 b = opaque(Vec4{ 4.0f, 3.0f, 2.0f, 1.0f });
    EMBER_CHECK_EQ(dot(a, b), 20.0f);
    EMBER_CHECK_VEC4_NEAR(a + b, (Vec4{ 5.0f, 5.0f, 5.0f, 5.0f }), 0.0f);
    EMBER_CHECK_VEC4_NEAR(a - b, (Vec4{ -3.0f, -1.0f, 1.0f, 3.0f }), 0.0f);
    EMBER_CHECK_VEC4_NEAR(-a * 2.0f, (Vec4{ -2.0f, -4.0f, -6.0f, -8.0f }), 0.0f);
    EMBER_CHECK_VEC4_NEAR(0.5f * a, (Vec4{ 0.5f, 1.0f, 1.5f, 2.0f }), 0.0f);
    EMBER_CHECK_VEC4_NEAR(to_vec4(Vec3{ 1.0f, 2.0f, 3.0f }, 1.0f), (Vec4{ 1.0f, 2.0f, 3.0f, 1.0f }), 0.0f);
    EMBER_CHECK_VEC3_NEAR(xyz(a), (Vec3{ 1.0f, 2.0f, 3.0f }), 0.0f);

    const Vec2 p = opaque(Vec2{ 3.0f, 4.0f });
    const Vec2 r = opaque(Vec2{ -1.0f, 0.5f });
    const Vec2 sum = p + r;
    const Vec2 difference = p - r;
    const Vec2 negated = -p;
    const Vec2 scaled = 2.0f * p;
    const Vec2 product = p * r;
    EMBER_CHECK(sum.x == 2.0f && sum.y == 4.5f);
    EMBER_CHECK(difference.x == 4.0f && difference.y == 3.5f);
    EMBER_CHECK(negated.x == -3.0f && negated.y == -4.0f);
    EMBER_CHECK(scaled.x == 6.0f && scaled.y == 8.0f);
    EMBER_CHECK(product.x == -3.0f && product.y == 2.0f);
    EMBER_CHECK_EQ(length(p), 5.0f);
    EMBER_CHECK_NEAR(length(normalize(p)), 1.0f, 2.0e-7f);
    EMBER_CHECK_EQ(dot(p, Vec2{ 1.0f, 1.0f }), 7.0f);
    const Vec2 q = lerp(p, Vec2{ 5.0f, 8.0f }, 0.5f);
    EMBER_CHECK_EQ(q.x, 4.0f);
    EMBER_CHECK_EQ(q.y, 6.0f);
}

EMBER_TEST(MathVector, Lerps)
{
    const Vec4 a{ 1.0f, -2.0f, 3.0f, 0.5f };
    const Vec4 b{ 5.0f, 2.0f, -1.0f, 1.5f };

    // Exact at t = 0; the midpoint is exact for these values.
    EMBER_CHECK_VEC4_NEAR(lerp(a, b, 0.0f), a, 0.0f);
    EMBER_CHECK_VEC4_NEAR(lerp(a, b, 0.5f), (Vec4{ 3.0f, 0.0f, 1.0f, 1.0f }), 0.0f);
    EMBER_CHECK_VEC4_NEAR(lerp(a, b, 1.0f), b, 0.0f);

    // lerp_to may write over an input.
    Vec4 in_place = a;
    lerp_to(&in_place, in_place, b, 0.25f);
    EMBER_CHECK_VEC4_NEAR(in_place, (Vec4{ 2.0f, -1.0f, 2.0f, 0.75f }), 0.0f);

    const Vec3 c{ 1.0f, 2.0f, 3.0f };
    const Vec3 d{ 3.0f, 6.0f, -3.0f };
    EMBER_CHECK_VEC3_NEAR(lerp(c, d, 0.0f), c, 0.0f);
    EMBER_CHECK_VEC3_NEAR(lerp(c, d, 0.5f), (Vec3{ 2.0f, 4.0f, 0.0f }), 0.0f);
}
