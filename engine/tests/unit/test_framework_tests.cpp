// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: test_framework_tests.cpp
// Brief: Tests for the test framework itself: checks are counted and failures recorded without
//        stopping the test, using a private Context so the outer test still passes.
// ================================================================================================

#include "ember/engine/test/test.hpp"

#include <cstdio>
#include <cstring>

using namespace ember;

EMBER_TEST(TestFramework, PassingChecksAreCounted)
{
    test::Context inner{};
    EMBER_CHECK(inner.check(true, "true", __FILE__, __LINE__));
    EMBER_CHECK(inner.check_eq(3, 3u, "3", "3u", __FILE__, __LINE__));
    EMBER_CHECK(inner.check_near(1.0f, 1.0005f, 0.001f, "a", "b", __FILE__, __LINE__));
    EMBER_CHECK_EQ(inner.checks(), 3u);
    EMBER_CHECK_EQ(inner.failures(), 0u);
}

EMBER_TEST(TestFramework, FailingChecksAreRecorded)
{
    // A Context reports its first failure in the FAIL marker and prints later ones as "also:" lines,
    // so the two lines that follow are expected.
    std::printf("[EMBER-TEST]   (expected: two 'also:' lines from a private context)\n");
    test::Context inner{};
    EMBER_CHECK(!inner.check(false, "false", __FILE__, __LINE__));
    EMBER_CHECK(!inner.check_eq(-1, 1u, "-1", "1u", __FILE__, __LINE__)); // No sign-conversion surprise.
    EMBER_CHECK(!inner.check_near(1.0f, 2.0f, 0.5f, "a", "b", __FILE__, __LINE__));
    EMBER_CHECK_EQ(inner.checks(), 3u);
    EMBER_CHECK_EQ(inner.failures(), 3u);
}

EMBER_TEST(TestFramework, FormatsValues)
{
    char text[64] = {};
    test::format_any(text, sizeof(text), -42);
    EMBER_CHECK(std::strcmp(text, "-42") == 0);
    test::format_any(text, sizeof(text), 255u);
    EMBER_CHECK(std::strcmp(text, "255 (0xff)") == 0);
    test::format_any(text, sizeof(text), 1.5f);
    EMBER_CHECK(std::strcmp(text, "1.500000 (0x3fc00000)") == 0);
    test::format_any(text, sizeof(text), true);
    EMBER_CHECK(std::strcmp(text, "true") == 0);
}

namespace
{

static u32 s_require_reached = 0;

void require_stops_early(test::Context& ember_ctx)
{
    EMBER_REQUIRE(ember_ctx.failures() == 1); // Fails: no failures yet. Returns here.
    ++s_require_reached;
}

} // namespace

EMBER_TEST(TestFramework, RequireReturnsEarly)
{
    test::Context inner;
    require_stops_early(inner); // Records one failure silently (a first failure prints no line).
    EMBER_CHECK_EQ(s_require_reached, 0u);
    EMBER_CHECK_EQ(inner.failures(), 1u);
}
