// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: core_tests.cpp
// Brief: Sanity checks for the build configuration and core types.
// ================================================================================================

#include "ember/engine/assert.hpp"
#include "ember/engine/config.hpp"
#include "ember/engine/log.hpp"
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
#else // EMBER_BUILD_DEBUG
    EMBER_CHECK_EQ(EMBER_ENABLE_ASSERTS, 0);
#endif // EMBER_BUILD_DEBUG
}

EMBER_TEST(Types, Sizes)
{
    EMBER_CHECK_EQ(sizeof(u8),   1u);
    EMBER_CHECK_EQ(sizeof(u16),  2u);
    EMBER_CHECK_EQ(sizeof(u32),  4u);
    EMBER_CHECK_EQ(sizeof(u64),  8u);
    EMBER_CHECK_EQ(sizeof(s64),  8u);
    EMBER_CHECK_EQ(sizeof(f32),  4u);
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
#else // EMBER_ENABLE_ASSERTS
    EMBER_CHECK_EQ(evaluated, 0);
#endif // EMBER_ENABLE_ASSERTS
}

namespace
{

class CaptureSink final : public log::Sink
{
public:
    void write(log::Level level, log::Channel channel, const char* line) override
    {
        last_level = level;
        last_channel = channel;
        std::strncpy(last_line, line, sizeof(last_line) - 1);
        last_line[sizeof(last_line) - 1] = '\0';
        ++count;
    }

    log::Level last_level = log::Level::Trace;
    log::Channel last_channel = log::Channel::Core;
    char last_line[log::kMaxLineLength] = {};
    u32 count = 0;
};

} // namespace

EMBER_TEST(Log, SinkReceivesFormattedLine)
{
    CaptureSink sink;
    EMBER_REQUIRE(log::add_sink(&sink));
    log::write_always(log::Level::Warning, log::Channel::Test, "value=%u name=%s", 42u, "ember");
    log::remove_sink(&sink);

    EMBER_CHECK_EQ(sink.count, 1u);
    EMBER_CHECK(sink.last_level == log::Level::Warning);
    EMBER_CHECK(sink.last_channel == log::Channel::Test);
    EMBER_CHECK(std::strstr(sink.last_line, "value=42 name=ember") != nullptr);
    EMBER_CHECK(std::strstr(sink.last_line, "warning test:") != nullptr);
}

EMBER_TEST(Log, RemovedSinkReceivesNothing)
{
    CaptureSink sink{};
    EMBER_REQUIRE(log::add_sink(&sink));
    log::remove_sink(&sink);
    log::write_always(log::Level::Info, log::Channel::Test, "after removal");
    EMBER_CHECK_EQ(sink.count, 0u);
}
