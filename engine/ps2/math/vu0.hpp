// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: vu0.hpp
// Brief: VU0 macro-mode routines: matrix product, transforms, lerps, the back-face test and the
//        frustum test. engine/math/reference.hpp has the scalar version of each, which the PC
//        runs and the PS2 tests compare against (math/vu0_tests.cpp: verdicts exactly, arithmetic
//        within a few ulps of the terms, as VU0 and the FPU round differently).
//
// Derived from doom3-bfg-ps2 src/ps2/math/vec_mat.{h,cpp} (frustum_cull is new).
//
// GCC never emits VU0 macro mode by itself, so anything that wants the vector unit asks for it in
// asm (GCC 15 syntax: $vf/$ACC prefixes, no .xyzw on full-width ops; vu-microprograms.md). The
// Vec4/Mat4/Frustum forms load whole qwords with lqc2. The Vec3 forms are for data already stored
// packed (12 bytes cannot be lqc2'd): they merge the three words into one 128-bit GPR with MMI
// shuffles and qmtc2 it, six instructions per operand. All are inline so their loads schedule
// into the caller's loop. Call them through the public functions (vector.hpp, matrix.hpp,
// geometry.hpp), which pick this file or the reference through backend.hpp.
//
// Any edit to an asm block or its constraints reruns math/vu0_tests.cpp in PCSX2 and, for a
// milestone gate, on hardware (performance.md).
// ================================================================================================
#pragma once

#include "ember/engine/math/scalar.hpp"
#include "ember/engine/math/types.hpp"

#if !EMBER_PLATFORM_PS2
    #error "vu0.hpp is PS2 only; include engine/math/backend.hpp"
#endif // !EMBER_PLATFORM_PS2

namespace ember::math::vu0
{

// Row-vector product: row i of the result is sum(a[i][j] * row j of b).
inline Mat4 multiply(const Mat4& a, const Mat4& b)
{
    Mat4 result;
    asm volatile("lqc2    $vf1, 0x00(%1)     \n\t" // vf1-vf4 = rows of a
                 "lqc2    $vf2, 0x10(%1)     \n\t"
                 "lqc2    $vf3, 0x20(%1)     \n\t"
                 "lqc2    $vf4, 0x30(%1)     \n\t"
                 "lqc2    $vf5, 0x00(%2)     \n\t" // vf5-vf8 = rows of b
                 "lqc2    $vf6, 0x10(%2)     \n\t"
                 "lqc2    $vf7, 0x20(%2)     \n\t"
                 "lqc2    $vf8, 0x30(%2)     \n\t"
                 "vmulax  $ACC, $vf5, $vf1   \n\t"
                 "vmadday $ACC, $vf6, $vf1   \n\t"
                 "vmaddaz $ACC, $vf7, $vf1   \n\t"
                 "vmaddw  $vf1, $vf8, $vf1   \n\t"
                 "vmulax  $ACC, $vf5, $vf2   \n\t"
                 "vmadday $ACC, $vf6, $vf2   \n\t"
                 "vmaddaz $ACC, $vf7, $vf2   \n\t"
                 "vmaddw  $vf2, $vf8, $vf2   \n\t"
                 "vmulax  $ACC, $vf5, $vf3   \n\t"
                 "vmadday $ACC, $vf6, $vf3   \n\t"
                 "vmaddaz $ACC, $vf7, $vf3   \n\t"
                 "vmaddw  $vf3, $vf8, $vf3   \n\t"
                 "vmulax  $ACC, $vf5, $vf4   \n\t"
                 "vmadday $ACC, $vf6, $vf4   \n\t"
                 "vmaddaz $ACC, $vf7, $vf4   \n\t"
                 "vmaddw  $vf4, $vf8, $vf4   \n\t"
                 "sqc2    $vf1, 0x00(%0)     \n\t"
                 "sqc2    $vf2, 0x10(%0)     \n\t"
                 "sqc2    $vf3, 0x20(%0)     \n\t"
                 "sqc2    $vf4, 0x30(%0)     \n\t"
                 :
                 : "r"(&result), "r"(&a), "r"(&b)
                 : "memory");
    return result;
}

// v * m with all four components of v (w = 1 for points).
EMBER_FORCEINLINE Vec4 transform(const Vec4& v, const Mat4& m)
{
    Vec4 result;
    asm volatile("lqc2    $vf4, 0x00(%1)    \n\t" // vf4-vf7 = rows of m
                 "lqc2    $vf5, 0x10(%1)    \n\t"
                 "lqc2    $vf6, 0x20(%1)    \n\t"
                 "lqc2    $vf7, 0x30(%1)    \n\t"
                 "lqc2    $vf8, 0x00(%2)    \n\t" // vf8 = v
                 "vmulax  $ACC, $vf4, $vf8  \n\t" // v.x*row0 + v.y*row1 + v.z*row2 + v.w*row3
                 "vmadday $ACC, $vf5, $vf8  \n\t"
                 "vmaddaz $ACC, $vf6, $vf8  \n\t"
                 "vmaddw  $vf9, $vf7, $vf8  \n\t"
                 "sqc2    $vf9, 0x00(%0)    \n\t"
                 :
                 : "r"(&result), "r"(&m), "r"(&v)
                 : "memory");
    return result;
}

// { p, 1 } * m for a packed point. The merged vector's fourth lane is whatever the shuffle left
// and is never read: the row 3 term takes vf0's hardwired w = 1 instead.
EMBER_FORCEINLINE Vec4 project(const Vec3& p, const Mat4& m)
{
    Vec4 result;
    [[maybe_unused]] u32 t0;
    [[maybe_unused]] u32 t1;
    [[maybe_unused]] u32 t2;
    asm volatile("lw      %0, 0x0(%3)       \n\t" // merge p into one qword: { ?, z, y, x }
                 "lw      %1, 0x4(%3)       \n\t"
                 "lw      %2, 0x8(%3)       \n\t"
                 "pextlw  %0, %1, %0        \n\t"
                 "pcpyld  %0, %2, %0        \n\t"
                 "qmtc2   %0, $vf8          \n\t"
                 "lqc2    $vf4, 0x00(%4)    \n\t" // vf4-vf7 = rows of m
                 "lqc2    $vf5, 0x10(%4)    \n\t"
                 "lqc2    $vf6, 0x20(%4)    \n\t"
                 "lqc2    $vf7, 0x30(%4)    \n\t"
                 "vmulax  $ACC, $vf4, $vf8  \n\t" // p.x*row0 + p.y*row1 + p.z*row2 + row3
                 "vmadday $ACC, $vf5, $vf8  \n\t"
                 "vmaddaz $ACC, $vf6, $vf8  \n\t"
                 "vmaddw  $vf9, $vf7, $vf0  \n\t"
                 "sqc2    $vf9, 0x00(%5)    \n\t"
                 : "=&r"(t0), "=&r"(t1), "=&r"(t2)
                 : "r"(&p), "r"(&m), "r"(&result)
                 : "memory");
    return result;
}

// out = (b - a) * t + a, the multiply and add as one VU multiply-accumulate. `out` may alias `a`
// or `b` (both are loaded first). VU0 delivers results only to memory, so prefer this form in
// loops over the value-returning lerp(), whose temporary the caller must copy out.
EMBER_FORCEINLINE void lerp_to(Vec4* out, const Vec4& a, const Vec4& b, f32 t)
{
    [[maybe_unused]] u32 scratch;
    asm("lqc2    $vf8,  %2           \n\t" // vf8 = a, vf9 = b
        "lqc2    $vf9,  %3           \n\t"
        "mfc1    %0, %4              \n\t" // vf10.x = t
        "qmtc2   %0, $vf10           \n\t"
        "vsub    $vf11, $vf9,  $vf8  \n\t" // vf11 = b - a
        "vmulax  $ACC,  $vf11, $vf10 \n\t" // ACC  = (b - a) * t
        "vmaddw  $vf11, $vf8,  $vf0  \n\t" // vf11 = ACC + a * 1
        "sqc2    $vf11, %1           \n\t"
        : "=&r"(scratch), "=m"(*out)
        : "m"(a), "m"(b), "f"(t));
}

// The packed form returns its result in GPRs, so the caller stores the three words straight into
// wherever its Vec3 lives (an sqc2 would need an aligned home and a copy out of it).
EMBER_FORCEINLINE Vec3 lerp(const Vec3& a, const Vec3& b, f32 t)
{
    u32 rx;
    u32 ry;
    u32 rz;
    asm("lw      %0, 0x0(%3)            \n\t" // vf8 = { ?, a.z, a.y, a.x }
        "lw      %1, 0x4(%3)            \n\t"
        "lw      %2, 0x8(%3)            \n\t"
        "pextlw  %0, %1, %0             \n\t"
        "pcpyld  %0, %2, %0             \n\t"
        "qmtc2   %0, $vf8               \n\t"
        "lw      %0, 0x0(%4)            \n\t" // vf9 = { ?, b.z, b.y, b.x }
        "lw      %1, 0x4(%4)            \n\t"
        "lw      %2, 0x8(%4)            \n\t"
        "pextlw  %0, %1, %0             \n\t"
        "pcpyld  %0, %2, %0             \n\t"
        "qmtc2   %0, $vf9               \n\t"
        "mfc1    %0, %5                 \n\t" // vf10.x = t
        "qmtc2   %0, $vf10              \n\t"
        "vsub.xyz   $vf11, $vf9,  $vf8  \n\t" // vf11 = b - a
        "vmulax.xyz $ACC,  $vf11, $vf10 \n\t" // ACC  = (b - a) * t
        "vmaddw.xyz $vf11, $vf8,  $vf0  \n\t" // vf11 = ACC + a * 1
        "qmfc2   %0, $vf11              \n\t" // split the qword back into words
        "dsrl32  %1, %0, 0              \n\t"
        "pcpyud  %2, %0, %0             \n\t"
        : "=&r"(rx), "=&r"(ry), "=&r"(rz)
        : "r"(&a), "r"(&b), "f"(t), "m"(a), "m"(b));
    return Vec3{ float_from_bits(rx), float_from_bits(ry), float_from_bits(rz) };
}

// dot(v0 - eye, cross(v1 - v0, v2 - v0)) <= 0. The verdict leaves VU0 as the dot's raw bits:
// read as a signed integer they keep the float's order against zero (both zeros test <= 0), so
// the caller's test is an integer branch instead of a qmfc2 -> mtc1 -> c.le.s chain. The sll
// sign-extends the low word, which a 32-bit compare on MIPS64 requires.
EMBER_FORCEINLINE bool cull_back_facing(const Vec4& eye, const Vec4& v0, const Vec4& v1, const Vec4& v2)
{
    s32 dot_bits;
    asm("lqc2        $vf4, 0x0(%1)     \n\t" // vf4 = eye
        "lqc2        $vf5, 0x0(%2)     \n\t" // vf5 = v0
        "lqc2        $vf6, 0x0(%3)     \n\t" // vf6 = v1
        "lqc2        $vf7, 0x0(%4)     \n\t" // vf7 = v2
        "vsub.xyz    $vf8, $vf6, $vf5  \n\t" // vf8 = v1 - v0
        "vsub.xyz    $vf9, $vf7, $vf5  \n\t" // vf9 = v2 - v0
        "vsub.xyz    $vf7, $vf5, $vf4  \n\t" // vf7 = v0 - eye; independent of the cross
                                             // product, so it fills the FMAC latency shadow
        "vopmula.xyz $ACC, $vf8, $vf9  \n\t" // vf6 = cross(vf8, vf9)
        "vopmsub.xyz $vf6, $vf9, $vf8  \n\t"
        "vmul.xyz    $vf5, $vf7, $vf6  \n\t" // vf5.x = dot(vf7, vf6)
        "vaddy.x     $vf5, $vf5, $vf5  \n\t"
        "vaddz.x     $vf5, $vf5, $vf5  \n\t"
        "qmfc2       %0,   $vf5        \n\t" // low word = the dot product's bits
        "sll         %0,   %0, 0       \n\t" // sign-extend it for the 32-bit compare
        : "=r"(dot_bits)
        : "r"(&eye), "r"(&v0), "r"(&v1), "r"(&v2), "m"(eye), "m"(v0), "m"(v1), "m"(v2));
    return dot_bits <= 0;
}

// True when the box (center and half extents; w unused) is entirely behind one plane:
// n.c + d + |n|.e < 0. Four planes per pass in seven multiply-accumulates; the two passes' sign
// bits are ORed in GPRs, so there is no branch on VU flags. The padding planes give +1.
EMBER_FORCEINLINE bool frustum_cull(const Frustum& frustum, const Vec4& center, const Vec4& extents)
{
    u64 signs;
    u64 scratch;
    asm("lqc2    $vf1, 0x00(%2)     \n\t" // vf1 = center, vf2 = extents
        "lqc2    $vf2, 0x00(%3)     \n\t"
        "lqc2    $vf3, 0x00(%4)     \n\t" // planes 0-3: vf3 = nx, vf4 = ny, vf5 = nz, vf6 = d
        "lqc2    $vf4, 0x20(%4)     \n\t"
        "lqc2    $vf5, 0x40(%4)     \n\t"
        "lqc2    $vf6, 0x60(%4)     \n\t"
        "lqc2    $vf7, 0x10(%4)     \n\t" // planes 4-7: vf7 = nx, vf8 = ny, vf9 = nz, vf10 = d
        "lqc2    $vf8, 0x30(%4)     \n\t"
        "lqc2    $vf9, 0x50(%4)     \n\t"
        "lqc2    $vf10, 0x70(%4)    \n\t"
        "vmulax  $ACC, $vf3, $vf1   \n\t" // planes 0-3: n.c + d
        "vmadday $ACC, $vf4, $vf1   \n\t"
        "vmaddaz $ACC, $vf5, $vf1   \n\t"
        "vmaddaw $ACC, $vf6, $vf0   \n\t"
        "vabs    $vf3, $vf3         \n\t" // + |n|.e
        "vabs    $vf4, $vf4         \n\t"
        "vabs    $vf5, $vf5         \n\t"
        "vmaddax $ACC, $vf3, $vf2   \n\t"
        "vmadday $ACC, $vf4, $vf2   \n\t"
        "vmaddz  $vf11, $vf5, $vf2  \n\t"
        "vmulax  $ACC, $vf7, $vf1   \n\t" // planes 4-7, the same
        "vmadday $ACC, $vf8, $vf1   \n\t"
        "vmaddaz $ACC, $vf9, $vf1   \n\t"
        "vmaddaw $ACC, $vf10, $vf0  \n\t"
        "vabs    $vf7, $vf7         \n\t"
        "vabs    $vf8, $vf8         \n\t"
        "vabs    $vf9, $vf9         \n\t"
        "vmaddax $ACC, $vf7, $vf2   \n\t"
        "vmadday $ACC, $vf8, $vf2   \n\t"
        "vmaddz  $vf12, $vf9, $vf2  \n\t"
        "qmfc2   %0, $vf11          \n\t" // OR the eight distances' bits...
        "qmfc2   %1, $vf12          \n\t"
        "por     %0, %0, %1         \n\t"
        "pcpyud  %1, %0, %0         \n\t" // ...fold the four words into the low one...
        "or      %0, %0, %1         \n\t"
        "dsrl32  %1, %0, 0          \n\t"
        "or      %0, %0, %1         \n\t"
        "srl     %0, %0, 31         \n\t" // ...and keep the sign bit
        : "=&r"(signs), "=&r"(scratch)
        : "r"(&center), "r"(&extents), "r"(&frustum), "m"(frustum), "m"(center), "m"(extents));
    return signs != 0;
}

} // namespace ember::math::vu0
