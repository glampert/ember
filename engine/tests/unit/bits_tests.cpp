// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: bits_tests.cpp
// Brief: count_leading_zeros/count_trailing_zeros/highest_bit_index, population_count and the
//        power-of-two helpers. On PS2 these check the plzcw asm and the SWAR popcount against the
//        same expectations as the host's <bit> path.
// ================================================================================================

#include "ember/engine/bits.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;

namespace
{

// The obvious loop, as the reference.
u32 reference_leading_zeros(u32 value)
{
    u32 count = 0;

    for (u32 bit = 0x80000000u; bit != 0 && (value & bit) == 0; bit >>= 1)
    {
        ++count;
    }

    return count;
}

// Volatile so the compiler cannot fold the EE asm away for constant inputs.
static volatile u32 s_sink = 0;

u32 opaque(u32 value)
{
    s_sink = value;
    return s_sink;
}

} // namespace

EMBER_TEST(Bits, BitCast)
{
    // In constant expressions too: the bits of 1.0f, and back.
    static_assert(bit_cast<u32>(1.0f) == 0x3F800000u);
    static_assert(bit_cast<u32>(bit_cast<f32>(0xC0490FDBu)) == 0xC0490FDBu);

    volatile u32 bits = 0x40000000u; // 2.0f, through memory the optimizer cannot see
    EMBER_CHECK_EQ(bit_cast<f32>(static_cast<u32>(bits)), 2.0f);
    EMBER_CHECK_EQ(bit_cast<s32>(0xFFFFFFFFu), -1);
}

EMBER_TEST(Bits, LeadingZerosEdges)
{
    EMBER_CHECK_EQ(count_leading_zeros(opaque(0)), 32u);
    EMBER_CHECK_EQ(count_leading_zeros(opaque(1)), 31u);
    EMBER_CHECK_EQ(count_leading_zeros(opaque(0x7FFFFFFFu)), 1u);
    EMBER_CHECK_EQ(count_leading_zeros(opaque(0x80000000u)), 0u);
    EMBER_CHECK_EQ(count_leading_zeros(opaque(0xFFFFFFFFu)), 0u);
    EMBER_CHECK_EQ(count_leading_zeros(opaque(0x00010000u)), 15u);
}

EMBER_TEST(Bits, LeadingZerosEveryBitPosition)
{
    for (u32 bit = 0; bit < 32; ++bit)
    {
        const u32 power = 1u << bit;
        EMBER_CHECK_EQ(count_leading_zeros(opaque(power)), 31u - bit);

        // Every lower bit set as well: plzcw must not count the trailing ones.
        const u32 mask = power | (power - 1);
        EMBER_CHECK_EQ(count_leading_zeros(opaque(mask)), 31u - bit);
    }
}

EMBER_TEST(Bits, LeadingZerosMatchesReference)
{
    u32 value = 0x9E3779B9u;

    for (u32 i = 0; i < 1000; ++i)
    {
        value = value * 1664525u + 1013904223u;
        const u32 shifted = value >> (i % 32); // Spread the results over every count.
        EMBER_CHECK_EQ(count_leading_zeros(opaque(shifted)), reference_leading_zeros(shifted));
    }
}

EMBER_TEST(Bits, TrailingZeros)
{
    EMBER_CHECK_EQ(count_trailing_zeros(opaque(1)), 0u);
    EMBER_CHECK_EQ(count_trailing_zeros(opaque(0x80000000u)), 31u);
    EMBER_CHECK_EQ(count_trailing_zeros(opaque(0xFFFFFFFFu)), 0u);
    EMBER_CHECK_EQ(count_trailing_zeros(opaque(0x00012300u)), 8u);

    for (u32 bit = 0; bit < 32; ++bit)
    {
        EMBER_CHECK_EQ(count_trailing_zeros(opaque(0x80000000u | (1u << bit))), bit);
    }
}

EMBER_TEST(Bits, HighestBitIndex)
{
    EMBER_CHECK_EQ(highest_bit_index(opaque(1)), 0u);
    EMBER_CHECK_EQ(highest_bit_index(opaque(2)), 1u);
    EMBER_CHECK_EQ(highest_bit_index(opaque(3)), 1u);
    EMBER_CHECK_EQ(highest_bit_index(opaque(4096)), 12u);
    EMBER_CHECK_EQ(highest_bit_index(opaque(4097)), 12u);
    EMBER_CHECK_EQ(highest_bit_index(opaque(0xFFFFFFFFu)), 31u);
}

EMBER_TEST(Bits, PopulationCount)
{
    static_assert(population_count(0xF0F0u) == 8);

    EMBER_CHECK_EQ(population_count(opaque(0)), 0u);
    EMBER_CHECK_EQ(population_count(opaque(0xFFFFFFFFu)), 32u);
    EMBER_CHECK_EQ(population_count(opaque(0x80000001u)), 2u);

    u32 value = 0x2545F491u;

    for (u32 i = 0; i < 1000; ++i)
    {
        value = value * 1664525u + 1013904223u;
        u32 expected = 0;

        for (u32 bit = 0; bit < 32; ++bit)
        {
            expected += (value >> bit) & 1;
        }

        EMBER_CHECK_EQ(population_count(opaque(value)), expected);
    }
}

EMBER_TEST(Bits, PowersOfTwo)
{
    static_assert(is_power_of_two(64) && !is_power_of_two(0) && !is_power_of_two(96));

    EMBER_CHECK(!is_power_of_two(opaque(0)));
    EMBER_CHECK(is_power_of_two(opaque(1)));
    EMBER_CHECK(is_power_of_two(opaque(2)));
    EMBER_CHECK(!is_power_of_two(opaque(3)));
    EMBER_CHECK(is_power_of_two(opaque(0x80000000u)));
    EMBER_CHECK(!is_power_of_two(opaque(0x80000001u)));

    EMBER_CHECK_EQ(next_power_of_two(opaque(0)), 1u);
    EMBER_CHECK_EQ(next_power_of_two(opaque(1)), 1u);
    EMBER_CHECK_EQ(next_power_of_two(opaque(2)), 2u);
    EMBER_CHECK_EQ(next_power_of_two(opaque(3)), 4u);
    EMBER_CHECK_EQ(next_power_of_two(opaque(5)), 8u);
    EMBER_CHECK_EQ(next_power_of_two(opaque(86)), 128u);
    EMBER_CHECK_EQ(next_power_of_two(opaque(0x40000001u)), 0x80000000u);
    EMBER_CHECK_EQ(next_power_of_two(opaque(0x80000000u)), 0x80000000u);
}
