// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: float_conv_tests.cpp
// Brief: format_f32/parse_f32/parse_s64/parse_u64: golden values, malformed input, round trips,
//        and a digest that proves a PC and the PS2 produce the same text.
//
// The golden values and the digest come from an independent model with exact rationals (Python's
// Fraction: correctly rounded parsing with the EE's flush and saturation, and the shortest
// round-tripping digits, nearest first). Bits are written as bits: the EE compiler rounds float
// literals toward zero.
// ================================================================================================

#include "ember/engine/bits.hpp"
#include "ember/engine/float_conv.hpp"
#include "ember/engine/hash.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

#include <cstdio>

#if !EMBER_PLATFORM_PS2
    #include <cstdlib>
#endif // !EMBER_PLATFORM_PS2

using namespace ember;

namespace
{

struct FormatCase
{
    u32 bits;
    const char* text;
};

struct ParseCase
{
    const char* text;
    u32 bits;
};

// clang-format off
constexpr FormatCase kFormatCases[] = {
    { 0x3DCCCCCDu, "0.1" },
    { 0x3EAAAAABu, "0.33333334" },
    { 0x4B800000u, "16777216" },
    { 0x4CEB79A3u, "123456790" },
    { 0x7F7FFFFFu, "3.4028235e+38" },
    { 0x00800000u, "1.1754944e-38" },
    { 0x80000000u, "-0" },
    { 0x00000000u, "0" },
    { 0x3727C5ACu, "0.00001" },
    { 0x3727C5A1u, "9.99999e-06" },
    { 0x4E6E6B28u, "1e+09" },
    { 0x4E6E6B27u, "999999940" },
    { 0x3FC00000u, "1.5" },
    { 0x42C80000u, "100" },
    { 0x3F000000u, "0.5" },
    { 0x3A800000u, "0.0009765625" },
    { 0x40490FDBu, "3.1415927" },
    { 0xB48637BDu, "-2.5e-07" },
    { 0x7149F2CAu, "1e+30" },
    { 0xBF800000u, "-1" },
    { 0x477FE000u, "65504" },
    { 0x3E99999Au, "0.3" },
    { 0x0082AB1Eu, "1.2e-38" },
    { 0x3649539Cu, "3e-06" },
    // Powers of two: the float below is half as close, so the interval is narrower on that side
    // ("33554430" is the float below 2^25).
    { 0x4C000000u, "33554432" },
    { 0x0F800000u, "1.2621775e-29" },
};
constexpr ParseCase kParseCases[] = {
    { "16777217", 0x4B800000u },
    { "16777219", 0x4B800002u },
    { "0.1", 0x3DCCCCCDu },
    { "1.17549435e-38", 0x00800000u },
    { "1.1754942e-38", 0x00000000u },
    { "1.1754943e-38", 0x00800000u },
    { "3.4028235e38", 0x7F7FFFFFu },
    { "3.40282357e38", 0x7F7FFFFFu },
    { "1e39", 0x7F7FFFFFu },
    { "1e-50", 0x00000000u },
    { "-1e-50", 0x80000000u },
    { "1000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000", 0x7F7FFFFFu },
    { "0.0000000000000000000000000000001234567890123456789012345678901234567890123456789012345678901234567890", 0x0C20418Eu },
    { "16777217.000000000000000000000000000001", 0x4B800001u },
    { "16777217.0", 0x4B800000u },
    { "1e+0", 0x3F800000u },
    { "1E2", 0x42C80000u },
    { "-0.0", 0x80000000u },
    { "0e10", 0x00000000u },
    { "123456789", 0x4CEB79A3u },
    { "0.30000001192092896", 0x3E99999Au },
    { "9007199254740993", 0x5A000000u },
    { "-12.5e-3", 0xBC4CCCCDu },
    { "4.7019774e-38", 0x01800000u },
    { "2.9802322e-8", 0x33000000u },
    { "1.00000005960464477539", 0x3F800000u },
    { "1.000000059604644775390625", 0x3F800000u },
    { "1.0000000596046447753906250000001", 0x3F800001u },
    // The same halfway point with its deciding digit past the 128 digits kept: the dropped
    // nonzero digit still breaks the tie upwards; dropped zeros leave it to even.
    { "1.000000059604644775390625"
      "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
      "1", 0x3F800001u },
    { "1.000000059604644775390625"
      "00000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
      "0", 0x3F800000u },
};
// clang-format on
constexpr u64 kDigest = 0xF3A43F04B962993Eull; // 20000 values, seed 0xF10A7

// xorshift32, the same sequence as the model's.
class Random final
{
public:
    explicit Random(u32 seed)
        : m_state{ seed }
    {
    }

    u32 next()
    {
        m_state ^= m_state << 13;
        m_state ^= m_state >> 17;
        m_state ^= m_state << 5;
        return m_state;
    }

    // A normal float (or zero's neighbours excluded): any sign and fraction, exponent 1..254.
    u32 normal_bits()
    {
        const u32 exponent = 1 + next() % 254;
        return (next() & 0x807FFFFFu) | (exponent << 23);
    }

private:
    u32 m_state;
};

std::string_view format(f32 value, char (&text)[kMaxFloatChars])
{
    const u32 length = format_f32(value, text, sizeof(text));
    return std::string_view{ text, length };
}

} // namespace

EMBER_TEST(FloatConv, GoldenFormat)
{
    for (const FormatCase& entry : kFormatCases)
    {
        char text[kMaxFloatChars];
        const std::string_view result = format(bit_cast<f32>(entry.bits), text);

        if (!EMBER_CHECK(result == std::string_view{ entry.text }))
        {
            log::error(log::Channel::Test, "  0x%08x formats as \"%s\", expected \"%s\"", entry.bits, text, entry.text);
        }

        EMBER_CHECK_EQ(std::strlen(text), result.size()); // NUL-terminated
    }
}

// Floats no text parses back to print nine digits, rounded to nearest. On the EE exponent 0 reads
// as zero and exponent 255 is a value past the IEEE maximum; on a PC they are denormals, and Inf
// and NaN.
EMBER_TEST(FloatConv, OutsideTheParseableRange)
{
    // clang-format off
    const FormatCase kCases[] = {
#if EMBER_PLATFORM_PS2
        { 0x00000001u, "0" },
        { 0x807FFFFFu, "-0" },
        { 0x7F800000u, "3.40282367e+38" },
        { 0x7FFFFFFFu, "6.80564693e+38" },
        { 0xFF800001u, "-3.40282407e+38" },
#else  // EMBER_PLATFORM_PS2
        { 0x00000001u, "1.40129846e-45" },
        { 0x00000002u, "2.80259693e-45" }, // rounds up
        { 0x807FFFFFu, "-1.17549421e-38" },
        { 0x7F800000u, "inf" },
        { 0xFF800000u, "-inf" },
        { 0x7FC00000u, "nan" },
        { 0xFFC00001u, "nan" }, // no sign on a NaN
#endif // EMBER_PLATFORM_PS2
    };
    // clang-format on

    for (const FormatCase& entry : kCases)
    {
        char text[kMaxFloatChars];
        const std::string_view result = format(bit_cast<f32>(entry.bits), text);

        if (!EMBER_CHECK(result == std::string_view{ entry.text }))
        {
            log::error(log::Channel::Test, "  0x%08x formats as \"%s\", expected \"%s\"", entry.bits, text, entry.text);
        }
    }
}

EMBER_TEST(FloatConv, GoldenParse)
{
    for (const ParseCase& entry : kParseCases)
    {
        f32 value = 0.0f;
        EMBER_CHECK(parse_f32(entry.text, &value));
        EMBER_CHECK_EQ(bit_cast<u32>(value), entry.bits);
    }

    // The EE compiler turns this literal into a denormal; the parser gets the exact float.
    f32 smallest = 0.0f;
    EMBER_CHECK(parse_f32("1.17549435e-38", &smallest));
    EMBER_CHECK_EQ(bit_cast<u32>(smallest), 0x00800000u);
}

EMBER_TEST(FloatConv, Malformed)
{
    const char* const kMalformed[] = { "",    "-",    "01",  "-01",  "1.",  ".5",   "+1",  "1e",
                                       "1e+", "0x10", "inf", "NaN",  "1 ",  " 1",   "1,0", "1.5.",
                                       "--1", "1e5.", "e5",  "1ee5", "-.5", "0.e1", "00",  "1f" };

    for (const char* text : kMalformed)
    {
        f32 value = 42.0f;
        EMBER_CHECK(!parse_f32(text, &value));
        EMBER_CHECK_EQ(value, 42.0f); // Untouched.
    }

    // Not NUL-terminated: the length is the view's, not strlen's.
    const char digits[] = { '1', '2', '5' };
    f32 value = 0.0f;
    EMBER_CHECK(parse_f32(std::string_view{ digits, 2 }, &value));
    EMBER_CHECK_EQ(value, 12.0f);
}

EMBER_TEST(FloatConv, Integers)
{
    s64 s = 0;
    u64 u = 0;

    EMBER_CHECK(parse_s64("0", &s) && s == 0);
    EMBER_CHECK(parse_s64("-0", &s) && s == 0);
    EMBER_CHECK(parse_s64("9223372036854775807", &s) && s == 9223372036854775807ll);
    EMBER_CHECK(parse_s64("-9223372036854775808", &s) && s == -9223372036854775807ll - 1);
    EMBER_CHECK(!parse_s64("9223372036854775808", &s));
    EMBER_CHECK(!parse_s64("-9223372036854775809", &s));
    EMBER_CHECK(parse_u64("18446744073709551615", &u) && u == 18446744073709551615ull);
    EMBER_CHECK(!parse_u64("18446744073709551616", &u));
    EMBER_CHECK(!parse_u64("-1", &u));
    EMBER_CHECK(parse_u64("-0", &u) && u == 0);

    const char* const kMalformed[] = { "", "-", "01", "1.0", "1e3", "+1", " 1", "1 ", "0x1" };
    for (const char* text : kMalformed)
    {
        EMBER_CHECK(!parse_s64(text, &s));
        EMBER_CHECK(!parse_u64(text, &u));
    }
}

EMBER_TEST(FloatConv, RoundTrip)
{
#if EMBER_PLATFORM_PS2
    constexpr u32 kCount = 10000;
#else  // EMBER_PLATFORM_PS2
    constexpr u32 kCount = 100000;
#endif // EMBER_PLATFORM_PS2

    Random random{ 0xB17E5u };
    u32 failures = 0;

    for (u32 i = 0; i < kCount; ++i)
    {
        const u32 bits = random.normal_bits();
        char text[kMaxFloatChars];
        const std::string_view result = format(bit_cast<f32>(bits), text);
        f32 back = 0.0f;
        failures += parse_f32(result, &back) && bit_cast<u32>(back) == bits ? 0u : 1u;
    }

    EMBER_CHECK_EQ(failures, 0u);

    // Zero and the extremes.
    for (const u32 bits : { 0x00000000u, 0x80000000u, 0x00800000u, 0x80800000u, 0x7F7FFFFFu, 0xFF7FFFFFu })
    {
        char text[kMaxFloatChars];
        f32 back = 1.0f;
        EMBER_CHECK(parse_f32(format(bit_cast<f32>(bits), text), &back));
        EMBER_CHECK_EQ(bit_cast<u32>(back), bits);
    }
}

// The same text on both platforms, and the same text as the exact model: the digest covers the
// shortest-digits choice, the tie-breaks and the notation for 20000 values.
EMBER_TEST(FloatConv, CrossPlatformDigest)
{
    Random random{ 0xF10A7u };
    u64 hash = kFnv1a64Basis;

    for (u32 i = 0; i < 20000; ++i)
    {
        char text[kMaxFloatChars];
        hash = fnv1a64(format(bit_cast<f32>(random.normal_bits()), text), hash);
        hash = fnv1a64_byte(hash, ',');
    }

    EMBER_CHECK_EQ(hash, kDigest);
}

#if !EMBER_PLATFORM_PS2

// PC only: the C library's strtof is correctly rounded, so it is an oracle for random decimal
// text in the normal range (no denormals or overflow, where Ember flushes and saturates).
EMBER_TEST(FloatConv, ParseMatchesStrtof)
{
    Random random{ 0x57F0Fu };
    u32 mismatches = 0;

    for (u32 i = 0; i < 50000; ++i)
    {
        // d.ddddddddddd...e±NN with 1 to 20 digits and an exponent in [-37, 37].
        char text[48];
        u32 length = 0;
        const u32 digits = 1 + random.next() % 20;
        if ((random.next() & 1) != 0)
        {
            text[length++] = '-';
        }
        text[length++] = static_cast<char>('1' + random.next() % 9);
        if (digits > 1)
        {
            text[length++] = '.';
            for (u32 d = 1; d < digits; ++d)
            {
                text[length++] = static_cast<char>('0' + random.next() % 10);
            }
        }
        const s32 exponent = static_cast<s32>(random.next() % 75) - 37;
        length += static_cast<u32>(std::snprintf(text + length, sizeof(text) - length, "e%d", exponent));

        f32 ours = 0.0f;
        const bool parsed = parse_f32(std::string_view{ text, length }, &ours);
        const f32 reference = std::strtof(text, nullptr); // ember-lint: allow(float-conv)
        mismatches += parsed && bit_cast<u32>(ours) == bit_cast<u32>(reference) ? 0u : 1u;
    }

    EMBER_CHECK_EQ(mismatches, 0u);
}

#endif // !EMBER_PLATFORM_PS2
