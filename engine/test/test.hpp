// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: test.hpp
// Brief: Minimal unit-test framework for host and target. No exceptions, no allocation.
//
//   EMBER_TEST(Suite, Name) { EMBER_CHECK(x); EMBER_CHECK_EQ(a, b); EMBER_REQUIRE(ptr != nullptr); }
//
// EMBER_CHECK* record a failure and continue; EMBER_REQUIRE returns from the test body.
// Registration is a static object linked into an intrusive list (declaration order per file).
// The runner (engine/test/test_main.cpp) prints one marker line per test, then a summary that
// ember-run and CTest parse:
//
//   [EMBER-TEST] PASS Suite.Name
//   [EMBER-TEST] FAIL Suite.Name
//   EMBER_TESTS_DONE passed=<n> failed=<n>
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

#include <type_traits>
#include <utility>

namespace ember::test
{

class Context;
using TestFn = void (*)(Context& context);

struct TestCase
{
    const char* suite;
    const char* name;
    TestFn fn;
    TestCase* next;
};

// Links a test into the run list. Never const: the next test's Registrar writes this one's
// `m_case.next`, and a const object written after construction is undefined (with LTO the
// compiler placed const Registrars in read-only memory and the first link faulted).
class Registrar final
{
public:
    Registrar(const char* suite, const char* name, TestFn fn);

private:
    TestCase m_case;
};

// Formats a value for a failure message. Covers the types tests compare; extend as needed.
void format_value(char* out, usize size, bool value);
void format_value(char* out, usize size, s64 value);
void format_value(char* out, usize size, u64 value);
void format_value(char* out, usize size, f32 value);
void format_value(char* out, usize size, const void* value);
void format_value(char* out, usize size, const char* value);

template<typename T>
void format_any(char* out, usize size, const T& value)
{
    if constexpr (std::is_same_v<T, bool>)
    {
        format_value(out, size, value);
    }
    else if constexpr (std::is_enum_v<T>)
    {
        format_any(out, size, static_cast<std::underlying_type_t<T>>(value));
    }
    else if constexpr (std::is_integral_v<T> && std::is_signed_v<T>)
    {
        format_value(out, size, static_cast<s64>(value));
    }
    else if constexpr (std::is_integral_v<T>)
    {
        format_value(out, size, static_cast<u64>(value));
    }
    else if constexpr (std::is_same_v<T, f32>)
    {
        format_value(out, size, value);
    }
    else if constexpr (std::is_convertible_v<T, const char*>)
    {
        format_value(out, size, static_cast<const char*>(value));
    }
    else if constexpr (std::is_pointer_v<T> || std::is_null_pointer_v<T>)
    {
        format_value(out, size, static_cast<const void*>(value));
    }
    else
    {
        format_value(out, size, "<value>");
    }
}

class Context final
{
    // std::cmp_equal takes integers only: not bool or the character types.
    template<typename T>
    static constexpr bool is_plain_integer =
        std::is_integral_v<T> && !std::is_same_v<T, bool> && !std::is_same_v<T, char> && !std::is_same_v<T, char8_t> &&
        !std::is_same_v<T, char16_t> && !std::is_same_v<T, char32_t> && !std::is_same_v<T, wchar_t>;

public:
    bool check(bool ok, const char* expr, const char* file, int line);

    template<typename A, typename B>
    bool check_eq(const A& a, const B& b, const char* a_text, const char* b_text, const char* file, int line)
    {
        bool equal;
        if constexpr (is_plain_integer<A> && is_plain_integer<B>)
        {
            equal = std::cmp_equal(a, b); // No signed/unsigned surprises.
        }
        else
        {
            equal = (a == b);
        }

        if (equal)
        {
            return pass();
        }

        char a_value[64];
        char b_value[64];
        format_any(a_value, sizeof(a_value), a);
        format_any(b_value, sizeof(b_value), b);
        return fail_eq(a_text, b_text, a_value, b_value, file, line);
    }

    bool check_near(f32 a, f32 b, f32 epsilon, const char* a_text, const char* b_text, const char* file, int line);

    // Within max_ulps units in the last place, or within max_ulps * 2^-24 absolutely: near zero
    // the ulps shrink without bound, so a result such as sin(pi) is judged on the scale of the
    // function's range instead.
    bool check_ulps(f32 a, f32 b, u32 max_ulps, const char* a_text, const char* b_text, const char* file, int line);

    // A failure found outside the test body (the runner's heap ledger check).
    bool fail(const char* file, int line, const char* what);

    u32 checks() const { return m_checks; }
    u32 failures() const { return m_failures; }
    const char* first_failure() const { return m_first_failure; } // "file:line: detail", or ""

private:
    bool pass();
    bool fail_eq(const char* a_text, const char* b_text, const char* a_value, const char* b_value, const char* file,
                 int line);

    u32 m_checks = 0;
    u32 m_failures = 0;
    char m_first_failure[256] = {};
};

struct RunResult
{
    u32 passed;
    u32 failed;
    bool ok() const { return failed == 0 && passed > 0; } // A run with no tests is a failure.
};

// Runs every registered test whose "Suite.Name" contains `filter` (all when null or empty).
RunResult run_all(const char* filter);

// The number of floats between a and b (0 when equal; +0 and -0 are equal). Saturates.
u32 ulp_distance(f32 a, f32 b);

} // namespace ember::test

#define EMBER_TEST(suite, name)                                                                                      \
    static void ember_test_##suite##_##name(::ember::test::Context& ember_ctx);                                      \
    static ::ember::test::Registrar ember_registrar_##suite##_##name{ #suite, #name, &ember_test_##suite##_##name }; \
    static void ember_test_##suite##_##name([[maybe_unused]] ::ember::test::Context& ember_ctx)

#define EMBER_CHECK(cond) ember_ctx.check(static_cast<bool>(cond), #cond, __FILE__, __LINE__)
#define EMBER_CHECK_EQ(a, b) ember_ctx.check_eq((a), (b), #a, #b, __FILE__, __LINE__)
#define EMBER_CHECK_NEAR(a, b, epsilon) ember_ctx.check_near((a), (b), (epsilon), #a, #b, __FILE__, __LINE__)
#define EMBER_CHECK_ULPS(a, b, max_ulps) ember_ctx.check_ulps((a), (b), (max_ulps), #a, #b, __FILE__, __LINE__)

#define EMBER_REQUIRE(cond)     \
    do                          \
    {                           \
        if (!EMBER_CHECK(cond)) \
        {                       \
            return;             \
        }                       \
    } while (0)
