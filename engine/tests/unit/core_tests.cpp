// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: core_tests.cpp
// Brief: Sanity checks for the build configuration and core types.
// ================================================================================================

#include "ember/engine/assert.hpp"
#include "ember/engine/config.hpp"
#include "ember/engine/test/test.hpp"
#include "ember/engine/types.hpp"

#include <cstring>

using namespace ember;

EMBER_TEST(Config, ExactlyOnePlatform)
{
    EMBER_CHECK_EQ(EMBER_PLATFORM_PS2 + EMBER_PLATFORM_PC, 1);
    EMBER_CHECK_EQ(EMBER_PLATFORM_PS2 + EMBER_PLATFORM_WINDOWS + EMBER_PLATFORM_MACOS + EMBER_PLATFORM_LINUX, 1);
}

EMBER_TEST(Config, ExactlyOneBuildConfig)
{
    EMBER_CHECK_EQ(EMBER_BUILD_DEBUG + EMBER_BUILD_PROFILE + EMBER_BUILD_RELEASE, 1);
    EMBER_CHECK(std::strlen(kBuildConfigName) > 0);
    EMBER_CHECK(std::strlen(kPlatformName) > 0);
}

EMBER_TEST(Config, AssertsFollowConfig)
{
#if EMBER_BUILD_DEBUG
    EMBER_CHECK_EQ(EMBER_ENABLE_ASSERTS, 1);
#else  // EMBER_BUILD_DEBUG
    EMBER_CHECK_EQ(EMBER_ENABLE_ASSERTS, 0);
#endif // EMBER_BUILD_DEBUG
}

EMBER_TEST(Types, Sizes)
{
    EMBER_CHECK_EQ(sizeof(u8), 1u);
    EMBER_CHECK_EQ(sizeof(u16), 2u);
    EMBER_CHECK_EQ(sizeof(u32), 4u);
    EMBER_CHECK_EQ(sizeof(u64), 8u);
    EMBER_CHECK_EQ(sizeof(s64), 8u);
    EMBER_CHECK_EQ(sizeof(f32), 4u);
    EMBER_CHECK_EQ(sizeof(u128), 16u);
    EMBER_CHECK_EQ(sizeof(void*), sizeof(usize));
}

EMBER_TEST(Types, QwordLayout)
{
    Qword q;
    q.dw[0] = 0x0706050403020100ull;
    q.dw[1] = 0x0F0E0D0C0B0A0908ull;

    for (u32 i = 0; i < 16; ++i)
    {
        EMBER_CHECK_EQ(q.b[i], i); // Little-endian on both platforms.
    }

    EMBER_CHECK_EQ(q.sw[1], 0x07060504u);
    EMBER_CHECK_EQ(q.hw[7], 0x0F0Eu);
    EMBER_CHECK_EQ(alignof(Qword), 16u);
}

EMBER_TEST(Assert, VerifyPassesOnTrue)
{
    int evaluated = 0;
    EMBER_VERIFY(++evaluated == 1); // VERIFY always evaluates its condition.
    EMBER_CHECK_EQ(evaluated, 1);
}

EMBER_TEST(Assert, DisabledAssertDoesNotEvaluate)
{
    int evaluated = 0;
    EMBER_ASSERT(++evaluated == 1);

#if EMBER_ENABLE_ASSERTS
    EMBER_CHECK_EQ(evaluated, 1);
#else  // EMBER_ENABLE_ASSERTS
    EMBER_CHECK_EQ(evaluated, 0);
#endif // EMBER_ENABLE_ASSERTS
}
