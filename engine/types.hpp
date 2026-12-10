// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: types.hpp
// Brief: Ember's sized types and function attributes.
//
// The integer types are the fundamental types ps2sdk's tamtypes.h uses, on every platform:
// u32 is `unsigned int` and u64 is `unsigned long long`. (On the EE, std::uint32_t is
// `unsigned long`, so pointers to it don't convert to the SDK's u32*.) A side effect is one set
// of printf specifiers everywhere: %u/%d for 32 bits, %llu/%lld for 64 bits, %zu for usize.
// ================================================================================================
#pragma once

#include "ember/engine/config.hpp"

#include <climits>
#include <cstddef>

#if EMBER_PLATFORM_PS2
    #include <tamtypes.h>
#endif // EMBER_PLATFORM_PS2

namespace ember
{

using u8 = unsigned char;
using u16 = unsigned short;
using u32 = unsigned int;
using u64 = unsigned long long;

using s8 = signed char;
using s16 = short;
using s32 = int;
using s64 = long long;

using f32 = float;
using usize = std::size_t;
using isize = std::ptrdiff_t;

#if EMBER_PLATFORM_PS2
using u128 = ::u128; // tamtypes.h: unsigned int __attribute__((mode(TI)))
#else                // EMBER_PLATFORM_PS2
using u128 = unsigned __int128;
#endif               // EMBER_PLATFORM_PS2

// The 128-bit DMA/VIF/GIF transfer unit. Same members and layout as ps2sdk's qword_t, but
// 16-byte aligned: on the EE ABI qword_t (and u128) is only 8-byte aligned, and lq/sq silently
// ignore the low 4 address bits. Convert at SDK calls with to_sdk().
union alignas(16) Qword
{
    u128 qw;
    u8 b[16];
    u16 hw[8];
    u32 sw[4];
    u64 dw[2];
};

static_assert(sizeof(u8) == 1 && sizeof(u16) == 2 && sizeof(u32) == 4 && sizeof(u64) == 8);
static_assert(sizeof(s8) == 1 && sizeof(s16) == 2 && sizeof(s32) == 4 && sizeof(s64) == 8);

static_assert(sizeof(f32) == 4);
static_assert(sizeof(u128) == 16);
static_assert(sizeof(Qword) == 16 && alignof(Qword) == 16);

#if EMBER_PLATFORM_PS2

static_assert(__is_same(u32, ::u32) && __is_same(u64, ::u64) && __is_same(s32, ::s32),
              "ember types must match tamtypes.h");
static_assert(sizeof(Qword) == sizeof(::qword_t), "layout-compatible with qword_t");

inline ::qword_t* to_sdk(Qword* qword)
{
    return reinterpret_cast<::qword_t*>(qword);
}

inline const ::qword_t* to_sdk(const Qword* qword)
{
    return reinterpret_cast<const ::qword_t*>(qword);
}

#endif // EMBER_PLATFORM_PS2

template<typename T, size_t N>
constexpr int array_length(const T (&)[N])
{
    static_assert(N <= INT_MAX);
    return static_cast<int>(N);
}

} // namespace ember

#define EMBER_FORCEINLINE inline __attribute__((always_inline))
#define EMBER_NOINLINE __attribute__((noinline))

#define EMBER_PRINTF_FMT(fmt_index, first_arg) __attribute__((format(printf, fmt_index, first_arg)))
#define EMBER_RESTRICT __restrict

// Token pasting after expansion, and a name unique in the translation unit for a local a macro
// declares (EMBER_PROFILE_SCOPE's RAII object).
#define EMBER_CONCAT_IMPL(a, b) a##b
#define EMBER_CONCAT(a, b) EMBER_CONCAT_IMPL(a, b)
#define EMBER_UNIQUE_NAME(prefix) EMBER_CONCAT(prefix, __COUNTER__)

// EMBER_NOIPA: a function kept whole and called for real, with no inlining, cloning or
// interprocedural assumptions (GCC's noipa; noinline on Clang). For tests and samples that need a
// real call chain, such as the call stack's.
#if defined(__clang__)
    #define EMBER_COLD_FN __attribute__((cold, noinline))
    #define EMBER_NOIPA __attribute__((noinline))
#else // __clang__
    #define EMBER_COLD_FN __attribute__((cold, noinline, optimize("Os")))
    #define EMBER_NOIPA __attribute__((noipa))
#endif // __clang__
