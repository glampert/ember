// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: log_tests.cpp
// Brief: Log sinks, line formatting and truncation, and the runtime level/channel filters.
// ================================================================================================

#include "ember/engine/log.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;

namespace
{

class CaptureSink final : public log::Sink
{
public:
    void write(log::Level level, log::Channel channel, const char* line) override
    {
        last_level = level;
        last_channel = channel;
        last_length = std::strlen(line);
        std::strncpy(last_line, line, sizeof(last_line) - 1);
        last_line[sizeof(last_line) - 1] = '\0';
        ++count;
    }

    log::Level last_level = log::Level::Trace;
    log::Channel last_channel = log::Channel::Core;
    char last_line[log::kMaxLineLength] = {};
    usize last_length = 0;
    u32 count = 0;
};

// Adds a sink for the test's duration and restores the filters afterwards, so a failing check
// cannot leave the rest of the run filtered.
class SinkScope final
{
public:
    explicit SinkScope(log::Sink* sink)
        : m_sink{ sink }
        , m_min_level{ log::min_level() }
    {
        for (u32 i = 0; i < log::kChannelCount; ++i)
        {
            m_channels[i] = log::channel_enabled(static_cast<log::Channel>(i));
        }

        m_added = log::add_sink(sink);
    }

    ~SinkScope()
    {
        log::remove_sink(m_sink);
        log::set_min_level(m_min_level);

        for (u32 i = 0; i < log::kChannelCount; ++i)
        {
            log::set_channel_enabled(static_cast<log::Channel>(i), m_channels[i]);
        }
    }

    SinkScope(const SinkScope&) = delete;
    SinkScope& operator=(const SinkScope&) = delete;

    bool added() const { return m_added; }

private:
    log::Sink* m_sink;
    log::Level m_min_level;
    bool m_channels[log::kChannelCount] = {};
    bool m_added = false;
};

} // namespace

EMBER_TEST(Log, SinkReceivesFormattedLine)
{
    CaptureSink sink;
    {
        SinkScope scope{ &sink };
        EMBER_REQUIRE(scope.added());
        log::write_always(log::Level::Warning, log::Channel::Test, "value=%u name=%s", 42u, "ember");
    }

    EMBER_CHECK_EQ(sink.count, 1u);
    EMBER_CHECK(sink.last_level == log::Level::Warning);
    EMBER_CHECK(sink.last_channel == log::Channel::Test);
    EMBER_CHECK(std::strcmp(sink.last_line, "[EMBER] warning test: value=42 name=ember") == 0);
}

EMBER_TEST(Log, RemovedSinkReceivesNothing)
{
    CaptureSink sink;
    {
        SinkScope scope{ &sink };
        EMBER_REQUIRE(scope.added());
    }

    log::write_always(log::Level::Info, log::Channel::Test, "after removal");
    EMBER_CHECK_EQ(sink.count, 0u);
}

EMBER_TEST(Log, SinkSlotsAreLimited)
{
    CaptureSink sinks[log::kMaxSinks + 1];
    u32 added = 0;

    for (CaptureSink& sink : sinks)
    {
        added += log::add_sink(&sink) ? 1u : 0u;
    }

    for (CaptureSink& sink : sinks)
    {
        log::remove_sink(&sink);
    }

    // stdout holds the first slot; the runner registers no sinks of its own.
    EMBER_CHECK_EQ(added, log::kMaxSinks - 1);
}

EMBER_TEST(Log, LongLinesAreTruncated)
{
    char long_text[log::kMaxLineLength * 2];
    std::memset(long_text, 'x', sizeof(long_text) - 1);
    long_text[sizeof(long_text) - 1] = '\0';

    CaptureSink sink;
    {
        SinkScope scope{ &sink };
        EMBER_REQUIRE(scope.added());
        log::write_always(log::Level::Info, log::Channel::Test, "%s", long_text);
    }

    EMBER_CHECK_EQ(sink.count, 1u);
    EMBER_CHECK_EQ(sink.last_length, static_cast<usize>(log::kMaxLineLength - 1));
}

EMBER_TEST(Log, FiltersByLevel)
{
    CaptureSink sink;
    {
        SinkScope scope{ &sink };
        EMBER_REQUIRE(scope.added());

        log::set_min_level(log::Level::Warning);
        EMBER_CHECK(log::min_level() == log::Level::Warning);

        log::info(log::Channel::Test, "filtered out");
        log::warning(log::Channel::Test, "kept");
        log::error(log::Channel::Test, "kept");
        log::write(log::Level::Trace, log::Channel::Test, "filtered out");
        log::write_always(log::Level::Trace, log::Channel::Test, "write_always ignores filters");

#if EMBER_ENABLE_LOG
        EMBER_CHECK(!log::is_enabled(log::Level::Info, log::Channel::Test));
        EMBER_CHECK(log::is_enabled(log::Level::Error, log::Channel::Test));
#else  // EMBER_ENABLE_LOG
        EMBER_CHECK(!log::is_enabled(log::Level::Error, log::Channel::Test));
#endif // EMBER_ENABLE_LOG
    }

#if EMBER_ENABLE_LOG
    EMBER_CHECK_EQ(sink.count, 3u);
#else  // EMBER_ENABLE_LOG
    EMBER_CHECK_EQ(sink.count, 1u); // Only write_always.
#endif // EMBER_ENABLE_LOG
}

EMBER_TEST(Log, EveryLevelAndChannelIsNamed)
{
    const log::Level kLevels[] = { log::Level::Trace, log::Level::Info, log::Level::Warning, log::Level::Error,
                                   log::Level::Fatal };
    const char* const kLevelNames[] = { "trace", "info", "warning", "error", "FATAL" };

    for (int i = 0; i < array_length(kLevels); ++i)
    {
        EMBER_CHECK(std::strcmp(log::level_name(kLevels[i]), kLevelNames[i]) == 0);
    }

    // Every channel has its own name: a missing case would print "?" (or a neighbour's name).
    for (u32 i = 0; i < log::kChannelCount; ++i)
    {
        const char* name = log::channel_name(static_cast<log::Channel>(i));
        EMBER_REQUIRE(name != nullptr);
        EMBER_CHECK(std::strcmp(name, "?") != 0);

        for (u32 j = 0; j < i; ++j)
        {
            EMBER_CHECK(std::strcmp(name, log::channel_name(static_cast<log::Channel>(j))) != 0);
        }
    }
    EMBER_CHECK(std::strcmp(log::channel_name(log::Channel::Gfx), "gfx") == 0);
}

EMBER_TEST(Log, WriteAndTrace)
{
    CaptureSink sink;
    {
        SinkScope scope{ &sink };
        EMBER_REQUIRE(scope.added());
        log::set_min_level(log::Level::Trace);

        log::trace(log::Channel::Physics, "step %d", 3);
#if EMBER_ENABLE_LOG
        EMBER_CHECK(std::strcmp(sink.last_line, "[EMBER] trace physics: step 3") == 0);
#endif // EMBER_ENABLE_LOG

        log::write(log::Level::Error, log::Channel::Net, "code %u", 7u);
#if EMBER_ENABLE_LOG
        EMBER_CHECK(sink.last_level == log::Level::Error);
        EMBER_CHECK(std::strcmp(sink.last_line, "[EMBER] error net: code 7") == 0);
#endif // EMBER_ENABLE_LOG
    }

#if EMBER_ENABLE_LOG
    EMBER_CHECK_EQ(sink.count, 2u);
#else  // EMBER_ENABLE_LOG
    EMBER_CHECK_EQ(sink.count, 0u);
#endif // EMBER_ENABLE_LOG
}

EMBER_TEST(Log, FiltersByChannel)
{
    CaptureSink sink;
    {
        SinkScope scope{ &sink };
        EMBER_REQUIRE(scope.added());

        log::set_channel_enabled(log::Channel::Renderer, false);
        EMBER_CHECK(!log::channel_enabled(log::Channel::Renderer));
        EMBER_CHECK(log::channel_enabled(log::Channel::Test));

        log::warning(log::Channel::Renderer, "filtered out");
        log::warning(log::Channel::Test, "kept");

        log::set_channel_enabled(log::Channel::Renderer, true);
        log::warning(log::Channel::Renderer, "kept again");
    }

#if EMBER_ENABLE_LOG
    EMBER_CHECK_EQ(sink.count, 2u);
    EMBER_CHECK(sink.last_channel == log::Channel::Renderer);
#else  // EMBER_ENABLE_LOG
    EMBER_CHECK_EQ(sink.count, 0u);
#endif // EMBER_ENABLE_LOG
}

EMBER_TEST(Log, FiltersAreRestored)
{
    // Runs after the filter tests (registration order): their scopes must have undone everything.
    EMBER_CHECK(log::channel_enabled(log::Channel::Renderer));
    EMBER_CHECK(log::channel_enabled(log::Channel::Test));

#if EMBER_BUILD_DEBUG
    EMBER_CHECK(log::min_level() == log::Level::Trace);
#else  // EMBER_BUILD_DEBUG
    EMBER_CHECK(log::min_level() == log::Level::Info);
#endif // EMBER_BUILD_DEBUG
}

namespace
{

class FlushCountSink final : public log::Sink
{
public:
    void write(log::Level, log::Channel, const char*) override { ++lines; }
    void flush() override { ++flushes; }

    u32 lines = 0;
    u32 flushes = 0;
};

} // namespace

EMBER_TEST(Log, OnlyWriteAlwaysFlushes)
{
    FlushCountSink sink;
    SinkScope scope{ &sink };
    EMBER_REQUIRE(scope.added());

    log::info(log::Channel::Test, "an ordinary line");
    EMBER_CHECK_EQ(sink.flushes, 0u);

    log::write_always(log::Level::Info, log::Channel::Test, "a fatal path's line");
    EMBER_CHECK_EQ(sink.flushes, 1u);
    EMBER_CHECK_EQ(sink.lines, EMBER_ENABLE_LOG ? 2u : 1u);
}

EMBER_TEST(Log, StdoutIsASinkThatCanBeTurnedOff)
{
    EMBER_REQUIRE(log::stdout_enabled());

    // Off, the other sinks still get every line.
    FlushCountSink sink;
    SinkScope scope{ &sink };
    EMBER_REQUIRE(scope.added());
    log::set_stdout_enabled(false);
    EMBER_CHECK(!log::stdout_enabled());
    log::write_always(log::Level::Info, log::Channel::Test, "not on stdout");
    log::set_stdout_enabled(true);
    EMBER_CHECK(log::stdout_enabled());
    EMBER_CHECK_EQ(sink.lines, 1u);
}

EMBER_TEST(Log, StdoutWantedWhereSomethingReadsIt)
{
    EMBER_CHECK(log::detail::stdout_wanted(Platform::Pc, false));
    EMBER_CHECK(log::detail::stdout_wanted(Platform::Pc, true));
    EMBER_CHECK(log::detail::stdout_wanted(Platform::Ps2, true));   // PCSX2's HostFs, ps2link
    EMBER_CHECK(!log::detail::stdout_wanted(Platform::Ps2, false)); // a standalone console
}
