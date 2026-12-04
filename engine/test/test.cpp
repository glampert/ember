// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: test.cpp
// Brief: Test registry, checks and runner.
// ================================================================================================

#include "ember/engine/test/test.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"

#include <cstdio>
#include <cstring>

namespace ember::test
{
namespace
{

static TestCase* s_first = nullptr;
static TestCase* s_last = nullptr;

bool matches(const TestCase& test, const char* filter)
{
    if (filter == nullptr || filter[0] == '\0')
    {
        return true;
    }

    char full_name[256];
    std::snprintf(full_name, sizeof(full_name), "%s.%s", test.suite, test.name);
    return std::strstr(full_name, filter) != nullptr;
}

} // namespace

Registrar::Registrar(const char* suite, const char* name, TestFn fn)
    : m_case{ suite, name, fn, nullptr }
{
    if (s_last != nullptr)
    {
        s_last->next = &m_case;
    }
    else
    {
        s_first = &m_case;
    }
    s_last = &m_case;
}

void format_value(char* out, usize size, bool value)
{
    std::snprintf(out, size, "%s", value ? "true" : "false");
}

void format_value(char* out, usize size, s64 value)
{
    std::snprintf(out, size, "%lld", value);
}

void format_value(char* out, usize size, u64 value)
{
    std::snprintf(out, size, "%llu (0x%llx)", value, value);
}

void format_value(char* out, usize size, f32 value)
{
    // No %f: it goes through double. Integer and 6 fractional digits, plus the exact bits.
    u32 bits = 0;
    static_assert(sizeof(bits) == sizeof(value));
    std::memcpy(&bits, &value, sizeof(bits));

    const bool negative = value < 0.0f;
    const f32 magnitude = negative ? -value : value;
    if (magnitude >= 1.0e15f)
    {
        std::snprintf(out, size, "%s<large> (0x%08x)", negative ? "-" : "", bits);
        return;
    }

    const auto whole = static_cast<u64>(magnitude);
    const auto fraction = static_cast<u64>((magnitude - static_cast<f32>(whole)) * 1000000.0f);
    std::snprintf(out, size, "%s%llu.%06llu (0x%08x)", negative ? "-" : "", whole, fraction, bits);
}

void format_value(char* out, usize size, const void* value)
{
    std::snprintf(out, size, "%p", value);
}

void format_value(char* out, usize size, const char* value)
{
    std::snprintf(out, size, "\"%s\"", value != nullptr ? value : "(null)");
}

bool Context::pass()
{
    ++m_checks;
    return true;
}

bool Context::fail(const char* file, int line, const char* what)
{
    ++m_checks;
    ++m_failures;

    char detail[sizeof(m_first_failure)];
    std::snprintf(detail, sizeof(detail), "%s:%d: %s", file, line, what);

    if (m_failures == 1)
    {
        std::memcpy(m_first_failure, detail, sizeof(m_first_failure));
    }
    else
    {
        std::printf("[EMBER-TEST]   also: %s\n", detail);
    }

    return false;
}

bool Context::check(bool ok, const char* expr, const char* file, int line)
{
    return ok ? pass() : fail(file, line, expr);
}

bool Context::fail_eq(const char* a_text, const char* b_text, const char* a_value, const char* b_value,
                      const char* file, int line)
{
    char what[192];
    std::snprintf(what, sizeof(what), "%s == %s (%s vs %s)", a_text, b_text, a_value, b_value);
    return fail(file, line, what);
}

bool Context::check_near(f32 a, f32 b, f32 epsilon, const char* a_text, const char* b_text, const char* file, int line)
{
    const f32 difference = a > b ? a - b : b - a;
    if (difference <= epsilon)
    {
        return pass();
    }

    char a_value[48];
    char b_value[48];
    char epsilon_value[48];
    format_value(a_value, sizeof(a_value), a);
    format_value(b_value, sizeof(b_value), b);
    format_value(epsilon_value, sizeof(epsilon_value), epsilon);

    char what[192];
    std::snprintf(what, sizeof(what), "|%s - %s| <= %s (%s vs %s)", a_text, b_text, epsilon_value, a_value, b_value);

    return fail(file, line, what);
}

bool Context::check_ulps(f32 a, f32 b, u32 max_ulps, const char* a_text, const char* b_text, const char* file, int line)
{
    const u32 ulps = ulp_distance(a, b);
    const f32 difference = a > b ? a - b : b - a;
    const f32 floor = static_cast<f32>(max_ulps) * 5.9604645e-8f; // 2^-24

    if (ulps <= max_ulps || difference <= floor)
    {
        return pass();
    }

    char a_value[48];
    char b_value[48];
    format_value(a_value, sizeof(a_value), a);
    format_value(b_value, sizeof(b_value), b);

    char what[192];
    std::snprintf(what, sizeof(what), "%s ~ %s within %u ulps (%s vs %s: %u ulps)", a_text, b_text, max_ulps, a_value,
                  b_value, ulps);

    return fail(file, line, what);
}

u32 ulp_distance(f32 a, f32 b)
{
    // Sign-magnitude bits to a line of integers: -0 and +0 both map to 0.
    const auto ordered = [](f32 value) -> s64
    {
        u32 bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        const s64 magnitude = static_cast<s64>(bits & 0x7FFFFFFFu);
        return (bits & 0x80000000u) != 0 ? -magnitude : magnitude;
    };

    const s64 delta = ordered(a) - ordered(b);
    const s64 distance = delta < 0 ? -delta : delta;
    return distance > 0xFFFFFFFFll ? 0xFFFFFFFFu : static_cast<u32>(distance);
}

RunResult run_all(const char* filter)
{
    const bool filtered = filter != nullptr && filter[0] != '\0';
    log::info(log::Channel::Test, "Running unit tests (%s, %s)%s%s", kPlatformName, kBuildConfigName,
              filtered ? ", filter: " : "", filtered ? filter : "");

    RunResult result = { 0, 0 };
    for (const TestCase* test = s_first; test != nullptr; test = test->next)
    {
        if (!matches(*test, filter))
        {
            continue;
        }

        Context context{};
        const mem::LedgerSnapshot before = mem::ledger_snapshot();
        test->fn(context);

        // Every test leaves the heap as it found it (testing.md: the ledger check).
        const mem::LedgerSnapshot after = mem::ledger_snapshot();
        mem::Tag changed = mem::kInvalidTag;

        if (!mem::ledgers_equal(before, after, &changed))
        {
            const mem::Stats& was = changed == mem::kInvalidTag ? before.total : before.tags[static_cast<u32>(changed)];
            const mem::Stats& now = changed == mem::kInvalidTag ? after.total : after.tags[static_cast<u32>(changed)];
            char what[192];
            std::snprintf(what, sizeof(what), "heap ledger %s changed: %zu bytes in %zu allocations, was %zu in %zu",
                          changed == mem::kInvalidTag ? "total" : mem::tag_name(changed), now.requested_bytes,
                          now.count, was.requested_bytes, was.count);
            context.fail(__FILE__, __LINE__, what);
        }

        if (context.failures() == 0)
        {
            std::printf("[EMBER-TEST] PASS %s.%s\n", test->suite, test->name);
            ++result.passed;
        }
        else
        {
            std::printf("[EMBER-TEST] FAIL %s.%s (%s)\n", test->suite, test->name, context.first_failure());
            ++result.failed;
        }
    }

    if (result.passed + result.failed == 0)
    {
        log::write_always(log::Level::Error, log::Channel::Test, "No tests ran%s%s", filtered ? " for filter " : "",
                          filtered ? filter : "");
    }

    std::printf("EMBER_TESTS_DONE passed=%u failed=%u\n", result.passed, result.failed);
    std::fflush(stdout);
    return result;
}

} // namespace ember::test
