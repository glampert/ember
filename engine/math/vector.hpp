// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: vector.hpp
// Brief: Vec2/Vec3/Vec4 operations. Scalar C++ on both platforms (GCC keeps small vectors in FPU
//        registers, which a VU0 round trip through memory would lose), except the Vec4 and Vec3
//        lerps, which run on VU0 (backend.hpp).
//
// Products of two vectors are per component (as in shader languages); dot() and cross() are
// named. normalize() of a zero vector is zero on both platforms (rsqrt(0) saturates).
// ================================================================================================
#pragma once

#include "ember/engine/math/backend.hpp"
#include "ember/engine/math/scalar.hpp"
#include "ember/engine/math/types.hpp"

namespace ember
{

// ------------------------------------------------------------------------------------------------
// Vec2
// ------------------------------------------------------------------------------------------------

constexpr Vec2 operator+(const Vec2& a, const Vec2& b)
{
    return Vec2{ a.x + b.x, a.y + b.y };
}

constexpr Vec2 operator-(const Vec2& a, const Vec2& b)
{
    return Vec2{ a.x - b.x, a.y - b.y };
}

constexpr Vec2 operator-(const Vec2& v)
{
    return Vec2{ -v.x, -v.y };
}

constexpr Vec2 operator*(const Vec2& v, f32 s)
{
    return Vec2{ v.x * s, v.y * s };
}

constexpr Vec2 operator*(f32 s, const Vec2& v)
{
    return v * s;
}

constexpr Vec2 operator*(const Vec2& a, const Vec2& b)
{
    return Vec2{ a.x * b.x, a.y * b.y };
}

constexpr f32 dot(const Vec2& a, const Vec2& b)
{
    return a.x * b.x + a.y * b.y;
}

EMBER_FORCEINLINE f32 length(const Vec2& v)
{
    return math::sqrt(dot(v, v));
}

EMBER_FORCEINLINE Vec2 normalize(const Vec2& v)
{
    const Vec2 result = v * math::rsqrt(dot(v, v));
    EMBER_ASSERT_FINITE(result.x);
    EMBER_ASSERT_FINITE(result.y);
    return result;
}

constexpr Vec2 lerp(const Vec2& a, const Vec2& b, f32 t)
{
    return Vec2{ math::lerp(a.x, b.x, t), math::lerp(a.y, b.y, t) };
}

// ------------------------------------------------------------------------------------------------
// Vec3
// ------------------------------------------------------------------------------------------------

constexpr Vec3 operator+(const Vec3& a, const Vec3& b)
{
    return Vec3{ a.x + b.x, a.y + b.y, a.z + b.z };
}

constexpr Vec3 operator-(const Vec3& a, const Vec3& b)
{
    return Vec3{ a.x - b.x, a.y - b.y, a.z - b.z };
}

constexpr Vec3 operator-(const Vec3& v)
{
    return Vec3{ -v.x, -v.y, -v.z };
}

constexpr Vec3 operator*(const Vec3& v, f32 s)
{
    return Vec3{ v.x * s, v.y * s, v.z * s };
}

constexpr Vec3 operator*(f32 s, const Vec3& v)
{
    return v * s;
}

constexpr Vec3 operator*(const Vec3& a, const Vec3& b)
{
    return Vec3{ a.x * b.x, a.y * b.y, a.z * b.z };
}

// Divides each component (not a multiply by 1/s, which rounds differently).
constexpr Vec3 operator/(const Vec3& v, f32 s)
{
    return Vec3{ v.x / s, v.y / s, v.z / s };
}

constexpr Vec3& operator+=(Vec3& a, const Vec3& b)
{
    a = a + b;
    return a;
}

constexpr Vec3& operator-=(Vec3& a, const Vec3& b)
{
    a = a - b;
    return a;
}

constexpr Vec3& operator*=(Vec3& v, f32 s)
{
    v = v * s;
    return v;
}

constexpr f32 dot(const Vec3& a, const Vec3& b)
{
    return (a.x * b.x + a.y * b.y) + a.z * b.z;
}

// Right-handed: cross(x, y) == z.
constexpr Vec3 cross(const Vec3& a, const Vec3& b)
{
    return Vec3{ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

constexpr f32 length_squared(const Vec3& v)
{
    return dot(v, v);
}

EMBER_FORCEINLINE f32 length(const Vec3& v)
{
    return math::sqrt(dot(v, v));
}

EMBER_FORCEINLINE f32 distance(const Vec3& a, const Vec3& b)
{
    return length(a - b);
}

EMBER_FORCEINLINE Vec3 normalize(const Vec3& v)
{
    const Vec3 result = v * math::rsqrt(dot(v, v));
    EMBER_ASSERT_FINITE(result.x);
    EMBER_ASSERT_FINITE(result.y);
    EMBER_ASSERT_FINITE(result.z);
    return result;
}

constexpr Vec3 min(const Vec3& a, const Vec3& b)
{
    return Vec3{ math::min(a.x, b.x), math::min(a.y, b.y), math::min(a.z, b.z) };
}

constexpr Vec3 max(const Vec3& a, const Vec3& b)
{
    return Vec3{ math::max(a.x, b.x), math::max(a.y, b.y), math::max(a.z, b.z) };
}

EMBER_FORCEINLINE Vec3 abs(const Vec3& v)
{
    return Vec3{ math::abs(v.x), math::abs(v.y), math::abs(v.z) };
}

// (b - a) * t + a on VU0 for packed data. It only breaks even against scalar code (the merges cost
// what the fused multiply-add saves), so it is here for the packed vertex loops that already use
// VU0 around it.
EMBER_FORCEINLINE Vec3 lerp(const Vec3& a, const Vec3& b, f32 t)
{
    return math::backend::lerp(a, b, t);
}

// ------------------------------------------------------------------------------------------------
// Vec4
// ------------------------------------------------------------------------------------------------

constexpr Vec4 to_vec4(const Vec3& v, f32 w)
{
    return Vec4{ v.x, v.y, v.z, w };
}

constexpr Vec3 xyz(const Vec4& v)
{
    return Vec3{ v.x, v.y, v.z };
}

constexpr Vec4 operator+(const Vec4& a, const Vec4& b)
{
    return Vec4{ a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w };
}

constexpr Vec4 operator-(const Vec4& a, const Vec4& b)
{
    return Vec4{ a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w };
}

constexpr Vec4 operator-(const Vec4& v)
{
    return Vec4{ -v.x, -v.y, -v.z, -v.w };
}

constexpr Vec4 operator*(const Vec4& v, f32 s)
{
    return Vec4{ v.x * s, v.y * s, v.z * s, v.w * s };
}

constexpr Vec4 operator*(f32 s, const Vec4& v)
{
    return v * s;
}

constexpr f32 dot(const Vec4& a, const Vec4& b)
{
    return ((a.x * b.x + a.y * b.y) + a.z * b.z) + a.w * b.w;
}

// out = (b - a) * t + a on VU0; `out` may alias `a` or `b`. VU0 delivers results to memory, so
// in loops prefer this to lerp(), whose temporary the caller then copies out.
EMBER_FORCEINLINE void lerp_to(Vec4* out, const Vec4& a, const Vec4& b, f32 t)
{
    math::backend::lerp_to(out, a, b, t);
}

EMBER_FORCEINLINE Vec4 lerp(const Vec4& a, const Vec4& b, f32 t)
{
    Vec4 result;
    lerp_to(&result, a, b, t);
    return result;
}

} // namespace ember
