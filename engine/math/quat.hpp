// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: quat.hpp
// Brief: Quaternion rotations, with the same order as matrices: a * b applies a first, so
//        to_mat4(a * b) == to_mat4(a) * to_mat4(b) (row vectors, D-4).
//
// That is the reverse of the raw Hamilton product (which applies its right operand first):
// operator* computes hamilton(b, a). A rotation of `angle` radians about a unit axis is
// { axis * sin(angle / 2), cos(angle / 2) }; positive angles are counter-clockwise looking down
// the axis (right-handed), matching rotation_x/y/z in matrix.hpp.
// ================================================================================================
#pragma once

#include "ember/engine/math/scalar.hpp"
#include "ember/engine/math/types.hpp"
#include "ember/engine/math/vector.hpp"

namespace ember
{

// `axis` must have unit length.
EMBER_FORCEINLINE Quat from_axis_angle(const Vec3& axis, f32 angle)
{
    f32 s;
    f32 c;
    math::sincos(angle * 0.5f, &s, &c);
    return Quat{ axis.x * s, axis.y * s, axis.z * s, c };
}

// a, then b.
constexpr Quat operator*(const Quat& a, const Quat& b)
{
    // hamilton(p = b, q = a)
    return Quat{
        b.w * a.x + b.x * a.w + b.y * a.z - b.z * a.y,
        b.w * a.y - b.x * a.z + b.y * a.w + b.z * a.x,
        b.w * a.z + b.x * a.y - b.y * a.x + b.z * a.w,
        b.w * a.w - b.x * a.x - b.y * a.y - b.z * a.z,
    };
}

constexpr Quat conjugate(const Quat& q)
{
    return Quat{ -q.x, -q.y, -q.z, q.w };
}

constexpr f32 dot(const Quat& a, const Quat& b)
{
    return ((a.x * b.x + a.y * b.y) + a.z * b.z) + a.w * b.w;
}

EMBER_FORCEINLINE Quat normalize(const Quat& q)
{
    const f32 scale = math::rsqrt(dot(q, q));
    const Quat result{ q.x * scale, q.y * scale, q.z * scale, q.w * scale };
    EMBER_ASSERT_FINITE(result.w);
    return result;
}

// v rotated by the unit quaternion q: v + 2w (u x v) + 2 u x (u x v), with u = q.xyz.
constexpr Vec3 rotate(const Quat& q, const Vec3& v)
{
    const Vec3 u{ q.x, q.y, q.z };
    const Vec3 t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}

// Normalized linear interpolation along the shorter arc: cheap, constant direction, but not
// constant speed.
EMBER_FORCEINLINE Quat nlerp(const Quat& a, const Quat& b, f32 t)
{
    const f32 sign = dot(a, b) < 0.0f ? -1.0f : 1.0f;
    const Quat target{ b.x * sign, b.y * sign, b.z * sign, b.w * sign };
    return normalize(Quat{ math::lerp(a.x, target.x, t), math::lerp(a.y, target.y, t), math::lerp(a.z, target.z, t),
                           math::lerp(a.w, target.w, t) });
}

// Spherical interpolation along the shorter arc at constant speed. Nearly equal rotations (where
// sin of the angle loses precision) fall back to nlerp.
inline Quat slerp(const Quat& a, const Quat& b, f32 t)
{
    f32 cos_angle = dot(a, b);
    f32 sign = 1.0f;

    if (cos_angle < 0.0f)
    {
        cos_angle = -cos_angle;
        sign = -1.0f;
    }

    if (cos_angle > 0.9995f)
    {
        return nlerp(a, b, t);
    }

    const f32 angle = math::acos(cos_angle);
    const f32 inverse_sin = 1.0f / math::sin(angle);
    const f32 wa = math::sin((1.0f - t) * angle) * inverse_sin;
    const f32 wb = math::sin(t * angle) * inverse_sin * sign;
    return Quat{ a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb };
}

// The rotation matrix of a unit quaternion, for row vectors: v * to_mat4(q) == rotate(q, v).
constexpr Mat4 to_mat4(const Quat& q)
{
    const f32 xx = q.x * q.x;
    const f32 yy = q.y * q.y;
    const f32 zz = q.z * q.z;
    const f32 xy = q.x * q.y;
    const f32 xz = q.x * q.z;
    const f32 yz = q.y * q.z;
    const f32 wx = q.w * q.x;
    const f32 wy = q.w * q.y;
    const f32 wz = q.w * q.z;

    return Mat4{ { { 1.0f - 2.0f * (yy + zz), 2.0f * (xy + wz), 2.0f * (xz - wy), 0.0f },
                   { 2.0f * (xy - wz), 1.0f - 2.0f * (xx + zz), 2.0f * (yz + wx), 0.0f },
                   { 2.0f * (xz + wy), 2.0f * (yz - wx), 1.0f - 2.0f * (xx + yy), 0.0f },
                   { 0.0f, 0.0f, 0.0f, 1.0f } } };
}

} // namespace ember
