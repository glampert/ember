// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: test_framework_tests.cpp
// Brief: Tests for the test framework itself: checks are counted and failures recorded without
//        stopping the test, using a private Context so the outer test still passes.
// ================================================================================================

#include "ember/engine/bits.hpp"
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

EMBER_TEST(TestFramework, UlpDistance)
{
    // Bit patterns where exactness matters: the EE compiler rounds float literals toward zero.
    const f32 smallest_normal = bit_cast<f32>(0x00800000u);
    const f32 largest = bit_cast<f32>(0x7F7FFFFFu);

    EMBER_CHECK_EQ(test::ulp_distance(1.0f, 1.0f), 0u);
    EMBER_CHECK_EQ(test::ulp_distance(1.0f, bit_cast<f32>(0x3F800001u)), 1u); // The next float after 1.
    EMBER_CHECK_EQ(test::ulp_distance(bit_cast<f32>(0x3F800001u), 1.0f), 1u);
    EMBER_CHECK_EQ(test::ulp_distance(0.0f, -0.0f), 0u);
    EMBER_CHECK_EQ(test::ulp_distance(smallest_normal, -smallest_normal), 0x01000000u); // Across zero.
    EMBER_CHECK_EQ(test::ulp_distance(-2.0f, bit_cast<f32>(0xC0000001u)), 1u);
    EMBER_CHECK_EQ(test::ulp_distance(-largest, largest), 0xFEFFFFFEu);
}

EMBER_TEST(TestFramework, UlpChecks)
{
    test::Context inner{};
    const f32 two_ulps_up = bit_cast<f32>(0x3F800002u);
    const f32 three_ulps_up = bit_cast<f32>(0x3F800003u);
    EMBER_CHECK(inner.check_ulps(1.0f, two_ulps_up, 2, "a", "b", __FILE__, __LINE__));
    EMBER_CHECK(inner.check_ulps(-8.742278e-8f, 0.0f, 2, "sin(pi)", "0", __FILE__, __LINE__)); // Absolute floor.
    EMBER_CHECK(!inner.check_ulps(1.0f, three_ulps_up, 2, "a", "b", __FILE__, __LINE__));
    EMBER_CHECK_EQ(inner.checks(), 3u);
    EMBER_CHECK_EQ(inner.failures(), 1u);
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
