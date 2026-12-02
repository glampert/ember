// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: qword.hpp
// Brief: Whole-qword copies and stores: on the EE, the R5900's 128-bit lq/sq.
//
// GCC never forms lq/sq on its own. A struct assignment of a 16-byte aligned type lowers to ld/sd
// pairs, and so does a store of a u128: twice the memory operations, and memory operations are
// what the EE is shortest of. These are for hot paths that move whole qwords, such as the display
// list. On PC they are 16-byte memcpys.
//
// Integer lq/sq, not VU0 lqc2/sqc2: what goes through here is GIF tags, VIF codes and packed
// colours as often as floats, and the integer path never reaches an FMAC that could flush a bit
// pattern it took for a denormal.
//
// Each asm names exactly the qwords it reads and writes instead of clobbering "memory", so a
// caller keeps its own state in registers across a run of them. Both pointers must be 16-byte
// aligned: lq/sq ignore the low four address bits instead of faulting (asserted in Debug).
//
// Derived from doom3-bfg-ps2: src/ps2/qwords.h.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/types.hpp"

#include <cstring>
#include <utility>

namespace ember
{
namespace detail
{

// The memory an asm below reads or writes, so its constraint covers exactly those bytes. u64 lanes
// rather than u128: only the object's address and size matter to a constraint.
template<u32 N>
struct alignas(16) QwordBlock
{
    u64 dwords[2 * N];
};

EMBER_FORCEINLINE bool is_qword_aligned(const void* address)
{
    return (reinterpret_cast<usize>(address) & 15u) == 0;
}

} // namespace detail

// One qword.
EMBER_FORCEINLINE void copy_qword(void* dst, const void* src)
{
    EMBER_ASSERT(detail::is_qword_aligned(dst) && detail::is_qword_aligned(src));

#if EMBER_PLATFORM_PS2
    auto& d = *static_cast<detail::QwordBlock<1>*>(dst);
    const auto& s = *static_cast<const detail::QwordBlock<1>*>(src);
    asm volatile("lq $8, 0x00(%1) \n\t"
                 "sq $8, 0x00(%2) \n\t"
                 : "=m"(d)
                 : "r"(&s), "r"(&d), "m"(s)
                 : "$8");
#else  // EMBER_PLATFORM_PS2
    std::memcpy(dst, src, 16);
#endif // EMBER_PLATFORM_PS2
}

// Two qwords. Both loads issue before either store, so neither store waits on its load.
EMBER_FORCEINLINE void copy_qword_pair(void* dst, const void* src)
{
    EMBER_ASSERT(detail::is_qword_aligned(dst) && detail::is_qword_aligned(src));

#if EMBER_PLATFORM_PS2
    auto& d = *static_cast<detail::QwordBlock<2>*>(dst);
    const auto& s = *static_cast<const detail::QwordBlock<2>*>(src);
    asm volatile("lq $8, 0x00(%1) \n\t"
                 "lq $9, 0x10(%1) \n\t"
                 "sq $8, 0x00(%2) \n\t"
                 "sq $9, 0x10(%2) \n\t"
                 : "=m"(d)
                 : "r"(&s), "r"(&d), "m"(s)
                 : "$8", "$9");
#else  // EMBER_PLATFORM_PS2
    std::memcpy(dst, src, 32);
#endif // EMBER_PLATFORM_PS2
}

// N qwords, unrolled into pairs at compile time. The two ranges must not overlap.
template<u32 N>
EMBER_FORCEINLINE void copy_qwords(void* dst, const void* src)
{
    static_assert(N > 0, "nothing to copy");

    u8* const d = static_cast<u8*>(dst);
    const u8* const s = static_cast<const u8*>(src);

    [d, s]<u32... I>(std::integer_sequence<u32, I...>)
    {
        (copy_qword_pair(d + (I * 32), s + (I * 32)), ...);
    }(std::make_integer_sequence<u32, N / 2>{});

    if constexpr ((N & 1) != 0)
    {
        copy_qword(d + ((N - 1) * 16), s + ((N - 1) * 16));
    }
}

// One qword from two 64-bit halves, `lo` at the lower address, in a single sq. The halves meet in
// a register (pcpyld) instead of going out as two sd.
EMBER_FORCEINLINE void store_qword(void* dst, u64 lo, u64 hi)
{
    EMBER_ASSERT(detail::is_qword_aligned(dst));

#if EMBER_PLATFORM_PS2
    auto& d = *static_cast<detail::QwordBlock<1>*>(dst);
    asm volatile("pcpyld $8, %2, %1   \n\t"
                 "sq     $8, 0x00(%3) \n\t"
                 : "=m"(d)
                 : "r"(lo), "r"(hi), "r"(&d)
                 : "$8");
#else  // EMBER_PLATFORM_PS2
    const u64 halves[2] = { lo, hi };
    std::memcpy(dst, halves, 16);
#endif // EMBER_PLATFORM_PS2
}

// The same from four 32-bit words, w0 at the lowest address.
EMBER_FORCEINLINE void store_qword(void* dst, u32 w0, u32 w1, u32 w2, u32 w3)
{
    store_qword(dst, static_cast<u64>(w0) | (static_cast<u64>(w1) << 32),
                static_cast<u64>(w2) | (static_cast<u64>(w3) << 32));
}

} // namespace ember
