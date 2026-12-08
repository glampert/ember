// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: types.hpp
// Brief: Math value types: vectors, quaternion, matrix, bounds, planes, frustum and Color. The
//        operations live in vector.hpp, quat.hpp, matrix.hpp and geometry.hpp (math.hpp has all).
//
// Conventions (docs/architecture/core.md §5):
// - Mat4 is row-major and vectors are rows: v' = v * M, so a * b applies a first (D-4).
// - Vec4, Quat, Mat4 and Frustum are 16-byte aligned: VU0 loads them with lqc2, and the DMAC can
//   send them. Vec3 is the 12-byte storage type (model data, bounds) with no alignment.
// - Every type is a trivial aggregate: brace-initialize it; copies stay the implicit ones
//   (an lq/sq copy operator was measured and lost in quake2-ps2; see engine/qword.hpp).
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/bits.hpp"
#include "ember/engine/types.hpp"

#include <type_traits>

namespace ember
{

struct Vec2
{
    f32 x;
    f32 y;

    // 0 = x; as Vec3's below.
    constexpr f32& operator[](u32 i)
    {
        EMBER_ASSERT_MSG(i < 2, "Vec2 index %u", i);
        if (std::is_constant_evaluated())
        {
            return i == 0 ? x : y;
        }
        return reinterpret_cast<f32*>(this)[i];
    }

    constexpr const f32& operator[](u32 i) const
    {
        EMBER_ASSERT_MSG(i < 2, "Vec2 index %u", i);
        if (std::is_constant_evaluated())
        {
            return i == 0 ? x : y;
        }
        return reinterpret_cast<const f32*>(this)[i];
    }
};

struct Vec3
{
    f32 x;
    f32 y;
    f32 z;

    // 0 = x. x, y and z are consecutive floats opening a standard-layout struct, so at run time
    // this is the indexed load a f32[3] gets; constant evaluation forbids the cast, so there the
    // component is picked by name.
    constexpr f32& operator[](u32 i)
    {
        EMBER_ASSERT_MSG(i < 3, "Vec3 index %u", i);
        if (std::is_constant_evaluated())
        {
            return i == 0 ? x : (i == 1 ? y : z);
        }
        return reinterpret_cast<f32*>(this)[i];
    }

    constexpr const f32& operator[](u32 i) const
    {
        EMBER_ASSERT_MSG(i < 3, "Vec3 index %u", i);
        if (std::is_constant_evaluated())
        {
            return i == 0 ? x : (i == 1 ? y : z);
        }
        return reinterpret_cast<const f32*>(this)[i];
    }
};

// One quadword: lqc2/sqc2 move it whole.
struct alignas(16) Vec4
{
    f32 x;
    f32 y;
    f32 z;
    f32 w;

    // As Vec3's.
    constexpr f32& operator[](u32 i)
    {
        EMBER_ASSERT_MSG(i < 4, "Vec4 index %u", i);
        if (std::is_constant_evaluated())
        {
            return i == 0 ? x : (i == 1 ? y : (i == 2 ? z : w));
        }
        return reinterpret_cast<f32*>(this)[i];
    }

    constexpr const f32& operator[](u32 i) const
    {
        EMBER_ASSERT_MSG(i < 4, "Vec4 index %u", i);
        if (std::is_constant_evaluated())
        {
            return i == 0 ? x : (i == 1 ? y : (i == 2 ? z : w));
        }
        return reinterpret_cast<const f32*>(this)[i];
    }
};

// A rotation: { axis * sin(angle / 2), cos(angle / 2) }. a * b applies a first, as for matrices.
struct alignas(16) Quat
{
    f32 x;
    f32 y;
    f32 z;
    f32 w;

    static constexpr Quat identity() { return Quat{ 0.0f, 0.0f, 0.0f, 1.0f }; }

    // 0 = x, 3 = w; as Vec3's above.
    constexpr f32& operator[](u32 i)
    {
        EMBER_ASSERT_MSG(i < 4, "Quat index %u", i);
        if (std::is_constant_evaluated())
        {
            return i == 0 ? x : (i == 1 ? y : (i == 2 ? z : w));
        }
        return reinterpret_cast<f32*>(this)[i];
    }

    constexpr const f32& operator[](u32 i) const
    {
        EMBER_ASSERT_MSG(i < 4, "Quat index %u", i);
        if (std::is_constant_evaluated())
        {
            return i == 0 ? x : (i == 1 ? y : (i == 2 ? z : w));
        }
        return reinterpret_cast<const f32*>(this)[i];
    }
};

// Row-major, row vectors: rows[3] holds the translation.
struct alignas(16) Mat4
{
    Vec4 rows[4];

    // An aggregate built in registers: inlined, GCC writes only the elements the caller keeps.
    static constexpr Mat4 identity()
    {
        return Mat4{ { { 1.0f, 0.0f, 0.0f, 0.0f },
                       { 0.0f, 1.0f, 0.0f, 0.0f },
                       { 0.0f, 0.0f, 1.0f, 0.0f },
                       { 0.0f, 0.0f, 0.0f, 1.0f } } };
    }
};

struct Aabb
{
    Vec3 min;
    Vec3 max;

    // Inside out, so expanding it by the first point gives that point.
    static constexpr Aabb empty()
    {
        // The IEEE maximum on both platforms (the EE's own goes further; see scalar.hpp).
        constexpr f32 kMax = bit_cast<f32>(0x7F7FFFFFu);
        return Aabb{ { kMax, kMax, kMax }, { -kMax, -kMax, -kMax } };
    }
};

struct Sphere
{
    Vec3 center;
    f32 radius;
};

// Points p with dot(normal, p) + d >= 0 are in front. The normal has unit length.
struct Plane
{
    Vec3 normal;
    f32 d;
};

// The six planes of a view volume, facing inwards, in the order left, right, bottom, top, near,
// far (extract_frustum). They are stored transposed, four planes per qword, so VU0 tests four at
// once: plane i is { nx[i / 4][i % 4], ny[...], nz[...], d[...] }. Planes 6 and 7 are padding that
// always passes (zero normal, d = 1). Use frustum_plane() to read one.
struct alignas(16) Frustum
{
    Vec4 nx[2];
    Vec4 ny[2];
    Vec4 nz[2];
    Vec4 d[2];
};

// The alpha value that means fully opaque, in the platform's native scale. The GS blends with
// (A - B) * alpha >> 7, so 0x80 is 1.0 on the PS2; PC colours are UNORM8, so 0xFF is 1.0.
// Colours store alpha in this scale, so no backend has to convert it.
#if EMBER_PLATFORM_PS2
constexpr u8 kColorAlphaOpaque = 0x80;
#else  // EMBER_PLATFORM_PS2
constexpr u8 kColorAlphaOpaque = 0xFF;
#endif // EMBER_PLATFORM_PS2

// An 8-bit RGBA colour. Build colours with opaque() and translucent() so alpha is in the
// native scale; a raw alpha byte means different things on each platform.
struct Color
{
    u8 r;
    u8 g;
    u8 b;
    u8 a;

    static constexpr Color opaque(u8 red, u8 green, u8 blue) { return Color{ red, green, blue, kColorAlphaOpaque }; }

    // alpha is the opacity in [0, 1].
    static constexpr Color translucent(u8 red, u8 green, u8 blue, f32 alpha)
    {
        const f32 clamped = alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha);
        return Color{ red, green, blue, static_cast<u8>(clamped * static_cast<f32>(kColorAlphaOpaque) + 0.5f) };
    }
};

// A 16-bit colour: 5 bits each of red, green and blue, and one alpha bit (bit 15). It is the GS's
// PSMCT16 texel, whose bit 15 is STP (the TEXA alpha select), and the memory card icon's texel.
// Channels are truncated from 8 bits; reading back widens them by repeating their top bits, so 0
// and 31 come back as 0 and 255.
struct Rgb555
{
    u16 bits;

    static constexpr Rgb555 from_rgb(u8 red, u8 green, u8 blue, bool alpha = true)
    {
        const u32 packed = (static_cast<u32>(red) >> 3) | ((static_cast<u32>(green) >> 3) << 5) |
                           ((static_cast<u32>(blue) >> 3) << 10) | (alpha ? 0x8000u : 0u);
        return Rgb555{ static_cast<u16>(packed) };
    }

    // The alpha bit is set when the colour is at least half opaque.
    static constexpr Rgb555 from_color(Color color)
    {
        return from_rgb(color.r, color.g, color.b, static_cast<u32>(color.a) * 2u >= kColorAlphaOpaque);
    }

    constexpr u8 r() const { return widen(bits & 0x1Fu); }
    constexpr u8 g() const { return widen((bits >> 5) & 0x1Fu); }
    constexpr u8 b() const { return widen((bits >> 10) & 0x1Fu); }
    constexpr bool alpha() const { return (bits & 0x8000u) != 0; }

    constexpr Color to_color() const { return Color{ r(), g(), b(), alpha() ? kColorAlphaOpaque : u8{ 0 } }; }

private:
    static constexpr u8 widen(u32 five_bits) { return static_cast<u8>((five_bits << 3) | (five_bits >> 2)); }
};

static_assert(sizeof(Vec2) == 8);
static_assert(sizeof(Vec3) == 12 && alignof(Vec3) == 4);
static_assert(sizeof(Vec4) == 16 && alignof(Vec4) == 16);
static_assert(sizeof(Quat) == 16 && alignof(Quat) == 16);
static_assert(sizeof(Mat4) == 64 && alignof(Mat4) == 16);
static_assert(sizeof(Aabb) == 24);
static_assert(sizeof(Sphere) == 16);
static_assert(sizeof(Plane) == 16);
static_assert(sizeof(Frustum) == 128 && alignof(Frustum) == 16);
static_assert(sizeof(Color) == 4);
static_assert(sizeof(Rgb555) == 2 && alignof(Rgb555) == 2);
static_assert(std::is_trivially_copyable_v<Rgb555>);
static_assert(std::is_trivially_copyable_v<Mat4> && std::is_aggregate_v<Mat4>);
static_assert(std::is_trivially_copyable_v<Frustum> && std::is_aggregate_v<Frustum>);

} // namespace ember
