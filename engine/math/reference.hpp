// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: reference.hpp
// Brief: Scalar versions of the VU0 routines (engine/ps2/math/vu0.hpp). The PC uses them as the
//        implementation; PS2 tests compare the VU0 code against them (math/vu0_tests.cpp).
//
// Each one performs VU0's operations in VU0's order (a VU0 multiply-add rounds the product and
// then the sum; GCC never fuses a*b + c on the EE), so the results stay close: in PCSX2 most are
// bit-identical and the rest within about two ulps of the terms' magnitude, as the EE FPU's and
// VU0's multipliers round differently. Verdicts (cull tests) agree. Change both versions together.
// Call these through the public functions in vector.hpp, matrix.hpp and geometry.hpp
// (backend.hpp picks the implementation).
// ================================================================================================
#pragma once

#include "ember/engine/math/scalar.hpp"
#include "ember/engine/math/types.hpp"

namespace ember::math::reference
{

// Row i of the product is a.rows[i].x * b.rows[0] + ... + a.rows[i].w * b.rows[3], summed in
// that order (vmulax, vmadday, vmaddaz, vmaddw).
EMBER_FORCEINLINE Vec4 transform(const Vec4& v, const Mat4& m)
{
    const Vec4* rows = m.rows;
    return Vec4{
        ((rows[0].x * v.x + rows[1].x * v.y) + rows[2].x * v.z) + rows[3].x * v.w,
        ((rows[0].y * v.x + rows[1].y * v.y) + rows[2].y * v.z) + rows[3].y * v.w,
        ((rows[0].z * v.x + rows[1].z * v.y) + rows[2].z * v.z) + rows[3].z * v.w,
        ((rows[0].w * v.x + rows[1].w * v.y) + rows[2].w * v.z) + rows[3].w * v.w,
    };
}

inline Mat4 multiply(const Mat4& a, const Mat4& b)
{
    return Mat4{ { transform(a.rows[0], b), transform(a.rows[1], b), transform(a.rows[2], b),
                   transform(a.rows[3], b) } };
}

// { p, 1 } * m: VU0 takes the last term from vf0.w = 1, and row * 1 is exact.
EMBER_FORCEINLINE Vec4 project(const Vec3& p, const Mat4& m)
{
    const Vec4* rows = m.rows;
    return Vec4{
        ((rows[0].x * p.x + rows[1].x * p.y) + rows[2].x * p.z) + rows[3].x,
        ((rows[0].y * p.x + rows[1].y * p.y) + rows[2].y * p.z) + rows[3].y,
        ((rows[0].z * p.x + rows[1].z * p.y) + rows[2].z * p.z) + rows[3].z,
        ((rows[0].w * p.x + rows[1].w * p.y) + rows[2].w * p.z) + rows[3].w,
    };
}

// (b - a) * t + a: exact at t = 0. `out` may alias `a` or `b`.
EMBER_FORCEINLINE void lerp_to(Vec4* out, const Vec4& a, const Vec4& b, f32 t)
{
    const Vec4 result{
        (b.x - a.x) * t + a.x,
        (b.y - a.y) * t + a.y,
        (b.z - a.z) * t + a.z,
        (b.w - a.w) * t + a.w,
    };
    *out = result;
}

EMBER_FORCEINLINE Vec3 lerp(const Vec3& a, const Vec3& b, f32 t)
{
    return Vec3{ (b.x - a.x) * t + a.x, (b.y - a.y) * t + a.y, (b.z - a.z) * t + a.z };
}

// dot(v0 - eye, cross(v1 - v0, v2 - v0)) <= 0, read as the dot's sign bit and zero test the way
// VU0 hands it back (an integer compare of the float's bits: +0 and -0 both count as <= 0).
EMBER_FORCEINLINE bool cull_back_facing(const Vec4& eye, const Vec4& v0, const Vec4& v1, const Vec4& v2)
{
    const f32 ax = v1.x - v0.x;
    const f32 ay = v1.y - v0.y;
    const f32 az = v1.z - v0.z;
    const f32 bx = v2.x - v0.x;
    const f32 by = v2.y - v0.y;
    const f32 bz = v2.z - v0.z;
    const f32 cx = v0.x - eye.x;
    const f32 cy = v0.y - eye.y;
    const f32 cz = v0.z - eye.z;

    // vopmula / vopmsub: ACC = a.yzx * b.zxy, then ACC - b.yzx * a.zxy.
    const f32 nx = ay * bz - by * az;
    const f32 ny = az * bx - bz * ax;
    const f32 nz = ax * by - bx * ay;

    // vmul, then vaddy.x and vaddz.x.
    const f32 dot = (cx * nx + cy * ny) + cz * nz;
    return static_cast<s32>(bits_of(dot)) <= 0;
}

// True when the box (center and half extents; w unused) is entirely behind one of the frustum's
// planes: n.c + d + |n|.e < 0 for that plane. Summed in VU0's order, and tested by sign bit as
// VU0 hands it back.
inline bool frustum_cull(const Frustum& frustum, const Vec4& center, const Vec4& extents)
{
    u32 signs = 0;

    for (u32 group = 0; group < 2; ++group)
    {
        for (u32 lane = 0; lane < 4; ++lane)
        {
            const f32 nx = frustum.nx[group][lane];
            const f32 ny = frustum.ny[group][lane];
            const f32 nz = frustum.nz[group][lane];
            const f32 distance =
                (((((nx * center.x + ny * center.y) + nz * center.z) + frustum.d[group][lane]) + abs(nx) * extents.x) +
                 abs(ny) * extents.y) +
                abs(nz) * extents.z;
            signs |= bits_of(distance);
        }
    }

    return (signs >> 31) != 0;
}

} // namespace ember::math::reference
