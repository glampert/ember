// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: assert.hpp
// Brief: Assertions and fatal errors.
//
//   EMBER_ASSERT / EMBER_ASSERT_MSG   per-frame checks; Debug only (off in Profile and Release).
//   EMBER_VERIFY / EMBER_VERIFY_MSG   load/init-time validation; checked in every build.
//   ember::fatal_error()              unrecoverable error; never returns, in every build.
//
// The asserted condition must be free of side effects: it is not evaluated when asserts are off.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember
{

[[noreturn]] EMBER_COLD_FN void fatal_error(const char* fmt, ...) EMBER_PRINTF_FMT(1, 2);

namespace detail
{
[[noreturn]] EMBER_COLD_FN void assert_failed(const char* kind, const char* expr, const char* file, int line);
[[noreturn]] EMBER_COLD_FN void assert_failed_msg(const char* kind, const char* expr, const char* file, int line,
                                                  const char* fmt, ...) EMBER_PRINTF_FMT(5, 6);
} // namespace detail
} // namespace ember

#define EMBER_VERIFY(cond) \
    (__builtin_expect(!!(cond), 1) ? (void)0 : ::ember::detail::assert_failed("VERIFY", #cond, __FILE__, __LINE__))

#define EMBER_VERIFY_MSG(cond, ...) \
    (__builtin_expect(!!(cond), 1)  \
         ? (void)0                  \
         : ::ember::detail::assert_failed_msg("VERIFY", #cond, __FILE__, __LINE__, __VA_ARGS__))

#if EMBER_ENABLE_ASSERTS
    #define EMBER_ASSERT(cond) \
        (__builtin_expect(!!(cond), 1) ? (void)0 : ::ember::detail::assert_failed("ASSERT", #cond, __FILE__, __LINE__))

    #define EMBER_ASSERT_MSG(cond, ...) \
        (__builtin_expect(!!(cond), 1)  \
             ? (void)0                  \
             : ::ember::detail::assert_failed_msg("ASSERT", #cond, __FILE__, __LINE__, __VA_ARGS__))
#else // EMBER_ENABLE_ASSERTS
    #define EMBER_ASSERT(cond)          ((void)sizeof(!(cond)))
    #define EMBER_ASSERT_MSG(cond, ...) ((void)sizeof(!(cond)))
#endif // EMBER_ENABLE_ASSERTS
