// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: scalar.hpp
// Brief: ember::math scalar functions in place of <cmath>: libm's float calls go through double,
//        which the EE does in software. The same code runs on both platforms (D-5).
//
// Derived from doom3-bfg-ps2 src/ps2/math/math.h (trigonometry, floor/ceil). The polynomials and
// argument reductions follow the Cephes Math Library's single-precision functions (sinf, cosf,
// atanf, asinf, expf, logf; Stephen L. Moshier).
//
// The EE FPU has no Inf or NaN: its format uses exponent 255 for ordinary numbers, so its largest
// float is 0x7FFFFFFF (about 6.8e38), where an IEEE float stops at 0x7F7FFFFF. Division by zero
// saturates to that maximum, denormals flush to zero and rounding truncates, constant folding of
// literals included (ps2-platform.md). These functions never produce Inf or NaN on either
// platform, and the PC versions copy the EE's results where that is cheap:
//
//   sqrt(-4) == 2               sqrt.s takes the magnitude
//   rsqrt(0) >= kFloatMax       the divide saturates (to 0x7FFFFFFF on the EE)
//   exp(100) == kFloatMax, exp(-100) == 0, log(0) == -kFloatMax
//
// kFloatMax is the IEEE maximum on both platforms, the range they share.
//
// Plain C++ is enough for the EE instructions: with Ember's flags GCC turns __builtin_sqrtf into
// sqrt.s, 1 / sqrt into rsqrt.s, __builtin_fabsf into abs.s and the min/max ternaries into
// min.s/max.s. floorf, sinf and the rest would be libm calls, hence the polynomials here.
//
// Accuracy (measured on PC and in PCSX2) is tabulated in docs/architecture/core.md §5.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/bits.hpp"
#include "ember/engine/types.hpp"

namespace ember::math
{

// The bits of a float and back, for the polynomials' exponent tricks and for exact constants:
// the EE compiler rounds decimal float literals toward zero (0.1f is 0x3DCCCCCC there, not
// 0x3DCCCCCD), so a value that must be exact on both platforms is written as bits.
constexpr u32 bits_of(f32 value)
{
    return bit_cast<u32>(value);
}

constexpr f32 float_from_bits(u32 bits)
{
    return bit_cast<f32>(bits);
}

// The largest IEEE float, 3.40282347e38 (the EE can go to 0x7FFFFFFF, about 6.8e38), and the
// smallest normal float, 2^-126 (the EE flushes anything smaller to zero).
constexpr f32 kFloatMax = float_from_bits(0x7F7FFFFFu);
constexpr f32 kFloatMin = float_from_bits(0x00800000u);

// pi, 2 pi and pi / 2 rounded to nearest (a literal would give the EE 0x40490FDA for pi).
constexpr f32 kPi = float_from_bits(0x40490FDBu);
constexpr f32 kTwoPi = float_from_bits(0x40C90FDBu);
constexpr f32 kHalfPi = float_from_bits(0x3FC90FDBu);

// False for Inf and NaN, which only a PC can produce: on the EE every bit pattern is a number.
constexpr bool is_finite([[maybe_unused]] f32 value)
{
#if EMBER_PLATFORM_PS2
    return true;
#else  // EMBER_PLATFORM_PS2
    return (bits_of(value) & 0x7F800000u) != 0x7F800000u;
#endif // EMBER_PLATFORM_PS2
}

} // namespace ember::math

// Asserts that a value is finite where it crosses an API boundary. Only a PC can make Inf or NaN,
// so it is a check on PC Debug builds and nothing on the PS2 (ps2-platform.md: EE FPU).
#if EMBER_PLATFORM_PS2
    #define EMBER_ASSERT_FINITE(value) ((void)sizeof(value))
#else // EMBER_PLATFORM_PS2
    #define EMBER_ASSERT_FINITE(value) EMBER_ASSERT_MSG(::ember::math::is_finite(value), "%s is not finite", #value)
#endif // EMBER_PLATFORM_PS2

namespace ember::math
{

// ------------------------------------------------------------------------------------------------
// Basics
// ------------------------------------------------------------------------------------------------

EMBER_FORCEINLINE f32 abs(f32 x)
{
    return __builtin_fabsf(x);
}

// sqrt(|x|), as sqrt.s computes it.
EMBER_FORCEINLINE f32 sqrt(f32 x)
{
#if EMBER_PLATFORM_PS2
    return __builtin_sqrtf(x);
#else  // EMBER_PLATFORM_PS2
    return __builtin_sqrtf(__builtin_fabsf(x));
#endif // EMBER_PLATFORM_PS2
}

// 1 / sqrt(|x|) (rsqrt.s). At zero the divide saturates (kFloatMax on a PC, the EE's 0x7FFFFFFF
// on hardware), so normalizing a zero vector gives zero.
EMBER_FORCEINLINE f32 rsqrt(f32 x)
{
#if EMBER_PLATFORM_PS2
    return 1.0f / __builtin_sqrtf(x);
#else  // EMBER_PLATFORM_PS2
    return x == 0.0f ? kFloatMax : 1.0f / __builtin_sqrtf(__builtin_fabsf(x));
#endif // EMBER_PLATFORM_PS2
}

EMBER_FORCEINLINE constexpr f32 min(f32 a, f32 b)
{
    return a < b ? a : b;
}

EMBER_FORCEINLINE constexpr f32 max(f32 a, f32 b)
{
    return a > b ? a : b;
}

EMBER_FORCEINLINE constexpr f32 clamp(f32 x, f32 low, f32 high)
{
    return min(max(x, low), high);
}

EMBER_FORCEINLINE constexpr f32 saturate(f32 x)
{
    return clamp(x, 0.0f, 1.0f);
}

// a + (b - a) * t: exact at t = 0.
EMBER_FORCEINLINE constexpr f32 lerp(f32 a, f32 b, f32 t)
{
    return a + (b - a) * t;
}

constexpr f32 deg_to_rad(f32 degrees)
{
    return degrees * (kPi / 180.0f);
}

constexpr f32 rad_to_deg(f32 radians)
{
    return radians * (180.0f / kPi);
}

// ------------------------------------------------------------------------------------------------
// Rounding. The EE has no floor.w.s/ceil.w.s, only the truncating cvt.w.s, which saturates past
// 2^31. Any float of magnitude 2^23 or more is already integral, so those return unchanged.
// ------------------------------------------------------------------------------------------------

EMBER_FORCEINLINE f32 trunc(f32 x)
{
    if (abs(x) >= 8388608.0f)
    {
        return x;
    }

    return static_cast<f32>(static_cast<s32>(x));
}

EMBER_FORCEINLINE f32 floor(f32 x)
{
    const f32 t = trunc(x);
    return t > x ? t - 1.0f : t;
}

EMBER_FORCEINLINE f32 ceil(f32 x)
{
    const f32 t = trunc(x);
    return t < x ? t + 1.0f : t;
}

// Halves round away from zero. x - trunc(x) is exact, so 0.49999997 rounds to 0 (adding 0.5
// first would round it up).
EMBER_FORCEINLINE f32 round(f32 x)
{
    const f32 t = trunc(x);
    const f32 fraction = x - t;

    if (fraction >= 0.5f)
    {
        return t + 1.0f;
    }

    if (fraction <= -0.5f)
    {
        return t - 1.0f;
    }

    return t;
}

// x - trunc(x / y) * y, with the sign of x. Inexact once the quotient passes 2^23 (libm's fmod is
// exact); y must not be zero.
EMBER_FORCEINLINE f32 fmod(f32 x, f32 y)
{
    EMBER_ASSERT_MSG(y != 0.0f, "fmod by zero");
    return x - trunc(x / y) * y;
}

// ------------------------------------------------------------------------------------------------
// Sine and cosine (Cephes sinf/cosf). |x| is reduced to r in [-pi/4, pi/4] by octant with a
// three-constant split of pi/4 (exact for the first 8192 radians), then a degree-7 odd sine or a
// degree-8 even cosine polynomial, picked by octant. Zero reduces to r = 0 exactly, so sin(0) is 0
// and cos(0) is 1. Accuracy falls slowly past 8192 radians; keep angles wrapped.
// ------------------------------------------------------------------------------------------------

namespace detail
{

EMBER_FORCEINLINE void reduce_octant(f32 ax, f32* r, s32* octant)
{
    // The conversion must not overflow (undefined on a PC, saturating on the EE).
    EMBER_ASSERT_MSG(ax < 1.0e9f, "angle too large for sin/cos");

    s32 j = static_cast<s32>(ax * 1.27323954473516f); // 4 / pi, truncated
    f32 y = static_cast<f32>(j);

    if ((j & 1) != 0)
    {
        ++j;
        y += 1.0f;
    }

    *octant = j & 7;
    *r = ((ax - y * 0.78515625f) - y * 2.4187564849853515625e-4f) - y * 3.77489497744594108e-8f;
}

EMBER_FORCEINLINE f32 sin_polynomial(f32 r)
{
    const f32 z = r * r;
    return ((-1.9515295891e-4f * z + 8.3321608736e-3f) * z - 1.6666654611e-1f) * z * r + r;
}

EMBER_FORCEINLINE f32 cos_polynomial(f32 r)
{
    const f32 z = r * r;
    return ((2.443315711809948e-5f * z - 1.388731625493765e-3f) * z + 4.166664568298827e-2f) * z * z - 0.5f * z + 1.0f;
}

} // namespace detail

// The reduction leaves an even octant: 0 and 4 take the sine polynomial, 2 and 6 the cosine one,
// and the upper half-turn (4, 6) negates. Cosine swaps the polynomials and also negates octant 2.
EMBER_FORCEINLINE f32 sin(f32 x)
{
    f32 r;
    s32 octant;
    detail::reduce_octant(abs(x), &r, &octant);
    f32 y = (octant & 3) == 2 ? detail::cos_polynomial(r) : detail::sin_polynomial(r);

    if (octant > 3)
    {
        y = -y;
    }

    return x < 0.0f ? -y : y;
}

EMBER_FORCEINLINE f32 cos(f32 x)
{
    f32 r;
    s32 octant;
    detail::reduce_octant(abs(x), &r, &octant);
    const bool negate = (octant > 3) != ((octant & 3) == 2);
    const f32 y = (octant & 3) == 2 ? detail::sin_polynomial(r) : detail::cos_polynomial(r);
    return negate ? -y : y;
}

// One reduction for both: the sine and cosine polynomials of r are the pair, swapped in the odd
// quadrants.
EMBER_FORCEINLINE void sincos(f32 x, f32* s, f32* c)
{
    f32 r;
    s32 octant;
    detail::reduce_octant(abs(x), &r, &octant);
    const f32 sp = detail::sin_polynomial(r);
    const f32 cp = detail::cos_polynomial(r);
    const bool swap = (octant & 3) == 2;
    const f32 sy = swap ? cp : sp;
    const f32 cy = swap ? sp : cp;
    const bool flip = octant > 3;

    *s = (x < 0.0f) != flip ? -sy : sy;
    *c = flip != swap ? -cy : cy;
}

// sin / cos; near the poles the divide saturates instead of reaching infinity.
EMBER_FORCEINLINE f32 tan(f32 x)
{
    f32 s;
    f32 c;
    sincos(x, &s, &c);
    return s / c;
}

// ------------------------------------------------------------------------------------------------
// Inverse trigonometry
// ------------------------------------------------------------------------------------------------

// Cephes atanf: fold |x| into [0, tan(pi/8)] with one of two identities, then an odd degree-9
// polynomial. The divides tolerate saturation (1 / FLT_MAX is zero).
EMBER_FORCEINLINE f32 atan(f32 x)
{
    const f32 ax = abs(x);
    f32 y;
    f32 z;

    if (ax > 2.414213562373095f)
    {
        y = kHalfPi;
        z = -1.0f / ax;
    }
    else if (ax > 0.4142135623730950f)
    {
        y = 0.25f * kPi;
        z = (ax - 1.0f) / (ax + 1.0f);
    }
    else
    {
        y = 0.0f;
        z = ax;
    }

    const f32 z2 = z * z;
    y +=
        z + z * z2 * (((8.05374449538e-2f * z2 - 1.38776856032e-1f) * z2 + 1.99777106478e-1f) * z2 - 3.33329491539e-1f);
    return x < 0.0f ? -y : y;
}

// Four-quadrant arc tangent with libm's conventions on the axes: atan2(0, x < 0) is pi,
// atan2(y != 0, 0) is +-pi/2 and atan2(0, 0) is 0.
EMBER_FORCEINLINE f32 atan2(f32 y, f32 x)
{
    if (x == 0.0f)
    {
        if (y > 0.0f)
        {
            return kHalfPi;
        }

        if (y < 0.0f)
        {
            return -kHalfPi;
        }

        return 0.0f;
    }

    const f32 a = atan(y / x);

    if (x < 0.0f)
    {
        return y >= 0.0f ? a + kPi : a - kPi;
    }

    return a;
}

// Cephes asinf: |x| above 1/2 goes through asin(x) = pi/2 - 2 asin(sqrt((1 - x) / 2)), then a
// degree-11 polynomial. Inputs beyond [-1, 1] clamp to +-pi/2 (libm returns NaN).
EMBER_FORCEINLINE f32 asin(f32 x)
{
    const f32 ax = abs(x);

    if (ax >= 1.0f)
    {
        return x < 0.0f ? -kHalfPi : kHalfPi;
    }

    const bool folded = ax > 0.5f;
    const f32 z = folded ? 0.5f * (1.0f - ax) : ax * ax;
    const f32 w = folded ? sqrt(z) : ax;
    f32 r = w + w * z *
                    ((((4.2163199048e-2f * z + 2.4181311049e-2f) * z + 4.5470025998e-2f) * z + 7.4953002686e-2f) * z +
                     1.6666752422e-1f);

    if (folded)
    {
        r = kHalfPi - 2.0f * r;
    }

    return x < 0.0f ? -r : r;
}

// Through the arc sine, choosing the identity that keeps its argument small. Inputs beyond
// [-1, 1] clamp to pi or 0.
EMBER_FORCEINLINE f32 acos(f32 x)
{
    if (x <= -1.0f)
    {
        return kPi;
    }

    if (x >= 1.0f)
    {
        return 0.0f;
    }

    if (x < -0.5f)
    {
        return kPi - 2.0f * asin(sqrt(0.5f * (1.0f + x)));
    }

    if (x > 0.5f)
    {
        return 2.0f * asin(sqrt(0.5f * (1.0f - x)));
    }

    return kHalfPi - asin(x);
}

// ------------------------------------------------------------------------------------------------
// Exponential and logarithm
// ------------------------------------------------------------------------------------------------

// Cephes expf: x = n ln2 + r with |r| <= ln2 / 2 (ln2 split in two for an exact reduction), a
// degree-6 polynomial for e^r, and 2^n through the exponent bits. Saturates to kFloatMax above
// ln(kFloatMax) on both platforms (the EE could go a little further); below ln(kFloatMin) it is 0,
// as the EE flushes what would be a denormal.
EMBER_FORCEINLINE f32 exp(f32 x)
{
    if (x > 88.7228391f)
    {
        return kFloatMax;
    }

    if (x < -87.3365448f)
    {
        return 0.0f;
    }

    const f32 n = floor(1.44269504088896341f * x + 0.5f);
    f32 r = x - n * 0.693359375f;
    r -= n * -2.12194440e-4f;

    const f32 z = r * r;
    const f32 e_r = (((((1.9875691500e-4f * r + 1.3981999507e-3f) * r + 8.3334519073e-3f) * r + 4.1665795894e-2f) * r +
                      1.6666665459e-1f) *
                         r +
                     5.0000001201e-1f) *
                        z +
                    r + 1.0f;

    // 2^n in two halves, so n = 128 (e^88.72 rounds up to it) and n = -126 stay representable.
    const s32 exponent = static_cast<s32>(n);
    const s32 half = exponent / 2;
    const f32 scale_a = float_from_bits(static_cast<u32>(half + 127) << 23);
    const f32 scale_b = float_from_bits(static_cast<u32>(exponent - half + 127) << 23);
    const f32 result = e_r * scale_a * scale_b;

    // A PC can round past kFloatMax to Inf, or below kFloatMin to a denormal: clamp both.
    if (result > kFloatMax)
    {
        return kFloatMax;
    }

    return result < kFloatMin ? 0.0f : result;
}

// Cephes logf: x = m 2^e with m in [sqrt(1/2), sqrt(2)), a degree-9 polynomial for log(m) and
// e ln2 added in two parts. log(0) is -kFloatMax (as is a denormal, which the EE reads as 0); a
// negative x asserts and takes |x|.
EMBER_FORCEINLINE f32 log(f32 x)
{
    EMBER_ASSERT_MSG(x >= 0.0f, "log of a negative number");
    x = abs(x);

    if (x < kFloatMin)
    {
        return -kFloatMax;
    }

#if !EMBER_PLATFORM_PS2
    if (!is_finite(x))
    {
        x = kFloatMax; // Only a PC can pass Inf.
    }
#endif // !EMBER_PLATFORM_PS2

    const u32 bits = bits_of(x);
    s32 e = static_cast<s32>((bits >> 23) & 0xFFu) - 126;
    f32 m = float_from_bits((bits & 0x807FFFFFu) | 0x3F000000u); // [0.5, 1)

    if (m < 0.707106781186547524f)
    {
        e -= 1;
        m = m + m - 1.0f;
    }
    else
    {
        m = m - 1.0f;
    }

    const f32 z = m * m;
    f32 y = ((((((((7.0376836292e-2f * m - 1.1514610310e-1f) * m + 1.1676998740e-1f) * m - 1.2420140846e-1f) * m +
                 1.4249322787e-1f) *
                    m -
                1.6668057665e-1f) *
                   m +
               2.0000714765e-1f) *
                  m -
              2.4999993993e-1f) *
                 m +
             3.3333331174e-1f) *
            m * z;

    const f32 fe = static_cast<f32>(e);
    y += -2.12194440e-4f * fe;
    y += -0.5f * z;
    return m + y + 0.693359375f * fe;
}

// exp(y log x) for x > 0. Its error grows with |y log x|: a few ulps at 2^20, more beyond.
// pow(0, y) is 0 for y > 0, 1 for y == 0 and kFloatMax for y < 0 (1/0 saturates); a negative x
// asserts and takes |x|.
EMBER_FORCEINLINE f32 pow(f32 x, f32 y)
{
    EMBER_ASSERT_MSG(x >= 0.0f, "pow of a negative number");
    x = abs(x);

    if (y == 0.0f)
    {
        return 1.0f;
    }

    if (x == 0.0f)
    {
        return y > 0.0f ? 0.0f : kFloatMax;
    }

    return exp(y * log(x));
}

} // namespace ember::math
