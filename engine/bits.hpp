// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: bits.hpp
// Brief: bit_cast, bit counting that compiles to one instruction on the EE, and power-of-two
//        helpers.
//
// __builtin_clz/__builtin_ctz (and so std::countl_zero/countr_zero) are libgcc calls on the EE.
// count_leading_zeros() uses the R5900's plzcw instead. On PC these are the <bit> functions.
//
// Derived from doom3-bfg-ps2: src/ps2/common.h (CountLeadingZeros, CountTrailingZeros).
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/types.hpp"

#include <bit>
#include <type_traits>

namespace ember
{

// A four-character code in file order: the u32 whose little-endian bytes are a, b, c, d. Every
// binary format's magic ("EMBS", "EINP"): a file starting with those four bytes reads as this.
constexpr u32 make_4cc(char a, char b, char c, char d)
{
    return static_cast<u32>(static_cast<u8>(a)) | (static_cast<u32>(static_cast<u8>(b)) << 8) |
           (static_cast<u32>(static_cast<u8>(c)) << 16) | (static_cast<u32>(static_cast<u8>(d)) << 24);
}

// The bits of `from` reinterpreted as a `To` of the same size, usable in constant expressions.
// The one place Ember names the compiler builtin (GCC and Clang both have it), so another
// compiler only needs this changed.
template<typename To, typename From>
EMBER_FORCEINLINE constexpr To bit_cast(const From& from)
{
    static_assert(sizeof(To) == sizeof(From), "bit_cast between types of different sizes");
    static_assert(std::is_trivially_copyable_v<To> && std::is_trivially_copyable_v<From>,
                  "bit_cast needs trivially copyable types");
    return __builtin_bit_cast(To, from);
}

// Leading zero bits of `value`: 32 for zero, 0 when bit 31 is set.
//
// plzcw counts the bits after bit 31 that equal it, so a value below 2^31 has plzcw + 1 leading
// zeros (zero included: 31 + 1). plzcw also writes the upper word's count into bits 32..63; the
// `sll 0` sign-extends the low word back into a proper 32-bit result.
EMBER_FORCEINLINE u32 count_leading_zeros(u32 value)
{
#if EMBER_PLATFORM_PS2
    if (static_cast<s32>(value) < 0)
    {
        return 0;
    }

    u32 count;
    asm("plzcw %0, %1\n\tsll %0, %0, 0" : "=r"(count) : "r"(value));
    return count + 1;
#else  // EMBER_PLATFORM_PS2
    return static_cast<u32>(std::countl_zero(value));
#endif // EMBER_PLATFORM_PS2
}

// The index of the lowest set bit. `value` must be nonzero.
EMBER_FORCEINLINE u32 count_trailing_zeros(u32 value)
{
    EMBER_ASSERT(value != 0);
    return 31 - count_leading_zeros(value & (0u - value));
}

// The index of the highest set bit (floor of log2). `value` must be nonzero.
EMBER_FORCEINLINE u32 highest_bit_index(u32 value)
{
    EMBER_ASSERT(value != 0);
    return 31 - count_leading_zeros(value);
}

// Set bits in `value`. The EE has no popcount instruction (__builtin_popcount is a libgcc call),
// so it uses the branch-free SWAR sum instead.
constexpr u32 population_count(u32 value)
{
#if EMBER_PLATFORM_PS2
    value = value - ((value >> 1) & 0x55555555u);
    value = (value & 0x33333333u) + ((value >> 2) & 0x33333333u);
    value = (value + (value >> 4)) & 0x0F0F0F0Fu;
    return (value * 0x01010101u) >> 24;
#else  // EMBER_PLATFORM_PS2
    return static_cast<u32>(std::popcount(value));
#endif // EMBER_PLATFORM_PS2
}

// Exactly one bit set (zero is not a power of two).
constexpr bool is_power_of_two(u32 value)
{
    return value != 0 && (value & (value - 1)) == 0;
}

// The smallest power of two >= `value` (1 for 0 and 1). `value` must be at most 2^31.
EMBER_FORCEINLINE u32 next_power_of_two(u32 value)
{
    EMBER_ASSERT(value <= 0x80000000u);
    return value <= 1 ? 1u : 1u << (32 - count_leading_zeros(value - 1));
}

} // namespace ember
