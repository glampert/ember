// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: math_test_support.hpp
// Brief: Test support for the math tests: a seeded random generator for floats, per-component
//        near checks for vectors, quaternions and matrices, the error measure the accuracy tests
//        report, and opaque() to keep an operation from folding at compile time.
// ================================================================================================
#pragma once

#include "ember/engine/math/math.hpp"
#include "ember/engine/test/test.hpp"

namespace ember::math_tests
{

// Returns `value` unknown to the optimizer. The math types are constexpr: with constant operands
// both compilers fold an operation at compile time (under host rounding, on the EE as well), so the
// check never runs the code under test. Pass operands through opaque() to test the target's
// arithmetic.
template<typename T>
T opaque(T value)
{
    asm volatile("" : "+m"(value));
    return value;
}

// xorshift32: the same sequence on every platform for a given seed.
class Random final
{
public:
    explicit Random(u32 seed)
        : m_state{ seed != 0 ? seed : 1 }
    {
    }

    u32 next()
    {
        m_state ^= m_state << 13;
        m_state ^= m_state >> 17;
        m_state ^= m_state << 5;
        return m_state;
    }

    // Uniform in [low, high).
    f32 uniform(f32 low, f32 high)
    {
        const f32 unit = static_cast<f32>(next() >> 8) * 5.9604645e-8f; // 2^-24
        return low + (high - low) * unit;
    }

    Vec3 vec3(f32 low, f32 high) { return Vec3{ uniform(low, high), uniform(low, high), uniform(low, high) }; }

    Vec4 vec4(f32 low, f32 high)
    {
        return Vec4{ uniform(low, high), uniform(low, high), uniform(low, high), uniform(low, high) };
    }

    Mat4 mat4(f32 low, f32 high)
    {
        return Mat4{ { vec4(low, high), vec4(low, high), vec4(low, high), vec4(low, high) } };
    }

    // A unit quaternion: a random axis and angle.
    Quat rotation()
    {
        Vec3 axis = vec3(-1.0f, 1.0f);
        if (length_squared(axis) < 0.01f)
        {
            axis = Vec3{ 0.0f, 0.0f, 1.0f };
        }
        return from_axis_angle(normalize(axis), uniform(-math::kPi, math::kPi));
    }

private:
    u32 m_state;
};

// The error of `actual` against `expected` in the units EMBER_CHECK_ULPS uses: ulps, or units of
// 2^-24 near zero, whichever is smaller.
inline u32 error_units(f32 actual, f32 expected)
{
    const u32 ulps = test::ulp_distance(actual, expected);
    const f32 difference = math::abs(actual - expected);
    const f32 units = difference * 16777216.0f; // / 2^-24
    if (units >= 4294967040.0f)
    {
        return ulps;
    }
    const u32 absolute = static_cast<u32>(math::ceil(units));
    return absolute < ulps ? absolute : ulps;
}

} // namespace ember::math_tests

#define EMBER_CHECK_VEC3_NEAR(a, b, epsilon)               \
    do                                                     \
    {                                                      \
        const ::ember::Vec3 check_a_ = (a);                \
        const ::ember::Vec3 check_b_ = (b);                \
        EMBER_CHECK_NEAR(check_a_.x, check_b_.x, epsilon); \
        EMBER_CHECK_NEAR(check_a_.y, check_b_.y, epsilon); \
        EMBER_CHECK_NEAR(check_a_.z, check_b_.z, epsilon); \
    } while (0)

#define EMBER_CHECK_VEC4_NEAR(a, b, epsilon)               \
    do                                                     \
    {                                                      \
        const ::ember::Vec4 check_a_ = (a);                \
        const ::ember::Vec4 check_b_ = (b);                \
        EMBER_CHECK_NEAR(check_a_.x, check_b_.x, epsilon); \
        EMBER_CHECK_NEAR(check_a_.y, check_b_.y, epsilon); \
        EMBER_CHECK_NEAR(check_a_.z, check_b_.z, epsilon); \
        EMBER_CHECK_NEAR(check_a_.w, check_b_.w, epsilon); \
    } while (0)

#define EMBER_CHECK_MAT4_NEAR(a, b, epsilon)                                              \
    do                                                                                    \
    {                                                                                     \
        const ::ember::Mat4 check_m_a_ = (a);                                             \
        const ::ember::Mat4 check_m_b_ = (b);                                             \
        for (::ember::u32 row_ = 0; row_ < 4; ++row_)                                     \
        {                                                                                 \
            EMBER_CHECK_VEC4_NEAR(check_m_a_.rows[row_], check_m_b_.rows[row_], epsilon); \
        }                                                                                 \
    } while (0)
