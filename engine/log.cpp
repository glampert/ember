// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: log.cpp
// Brief: Log formatting, filters and sinks. Lines go to every registered sink; the first is
//        stdout (PCSX2's emulog, a terminal, ps2client), which sys::boot can turn off.
// ================================================================================================

#include "ember/engine/log.hpp"
#include "ember/engine/assert.hpp"

#include <cstdarg>
#include <cstdio>

namespace ember::log
{
namespace
{

constexpr u32 kAllChannels = (kChannelCount == 32) ? ~0u : ((1u << kChannelCount) - 1);

#if EMBER_BUILD_DEBUG
constexpr Level kDefaultMinLevel = Level::Trace;
#else  // EMBER_BUILD_DEBUG
constexpr Level kDefaultMinLevel = Level::Info;
#endif // EMBER_BUILD_DEBUG

// stdout, in the first slot from the start, so the first line has somewhere to go.
class StdoutSink final : public Sink
{
public:
    void write(Level level, Channel, const char* line) override
    {
        if (!enabled)
        {
            return;
        }

        std::fputs(line, stdout);
        std::fputc('\n', stdout);

        if (level >= Level::Warning)
        {
            std::fflush(stdout);
        }
    }

    void flush() override
    {
        if (enabled)
        {
            std::fflush(stdout);
        }
    }

    bool enabled = true;
};

static StdoutSink s_stdout_sink;
static Sink* s_sinks[kMaxSinks] = { &s_stdout_sink };
static Level s_min_level = kDefaultMinLevel;
static u32 s_channel_mask = kAllChannels;

u32 channel_bit(Channel channel)
{
    return 1u << static_cast<u32>(channel);
}

void emit(Level level, Channel channel, const char* fmt, va_list args)
{
    char line[kMaxLineLength];
    const int prefix = std::snprintf(line, sizeof(line), "[EMBER] %s %s: ", level_name(level), channel_name(channel));

    if (prefix > 0 && static_cast<usize>(prefix) < sizeof(line))
    {
        std::vsnprintf(line + prefix, sizeof(line) - static_cast<usize>(prefix), fmt, args);
    }

    for (Sink* sink : s_sinks)
    {
        if (sink != nullptr)
        {
            sink->write(level, channel, line);
        }
    }
}

} // namespace

const char* level_name(Level level)
{
    switch (level)
    {
    case Level::Trace: return "trace";
    case Level::Info: return "info";
    case Level::Warning: return "warning";
    case Level::Error: return "error";
    case Level::Fatal: return "FATAL";
    }
    return "?";
}

const char* channel_name(Channel channel)
{
    switch (channel)
    {
    case Channel::Core: return "core";
    case Channel::Mem: return "mem";
    case Channel::Sys: return "sys";
    case Channel::Fs: return "fs";
    case Channel::Iop: return "iop";
    case Channel::Input: return "input";
    case Channel::Gfx: return "gfx";
    case Channel::Renderer: return "renderer";
    case Channel::Assets: return "assets";
    case Channel::Audio: return "audio";
    case Channel::Video: return "video";
    case Channel::World: return "world";
    case Channel::Physics: return "physics";
    case Channel::Net: return "net";
    case Channel::Test: return "test";
    case Channel::Game: return "game";
    case Channel::Count: break;
    }
    return "?";
}

void set_stdout_enabled(bool enabled)
{
    s_stdout_sink.enabled = enabled;
}

bool stdout_enabled()
{
    return s_stdout_sink.enabled;
}

namespace detail
{

bool stdout_wanted(Platform platform, bool host_answered)
{
    return platform == Platform::Pc || host_answered;
}

} // namespace detail

bool add_sink(Sink* sink)
{
    for (Sink*& slot : s_sinks)
    {
        if (slot == nullptr)
        {
            slot = sink;
            return true;
        }
    }
    return false;
}

void remove_sink(Sink* sink)
{
    for (Sink*& slot : s_sinks)
    {
        if (slot == sink)
        {
            slot = nullptr;
        }
    }
}

void set_min_level(Level level)
{
    s_min_level = level;
}

Level min_level()
{
    return s_min_level;
}

void set_channel_enabled(Channel channel, bool enabled)
{
    EMBER_ASSERT(channel < Channel::Count);

    if (enabled)
    {
        s_channel_mask |= channel_bit(channel);
    }
    else
    {
        s_channel_mask &= ~channel_bit(channel);
    }
}

bool channel_enabled(Channel channel)
{
    return (s_channel_mask & channel_bit(channel)) != 0;
}

void write_always(Level level, Channel channel, const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    emit(level, channel, fmt, args);
    va_end(args);

    for (Sink* sink : s_sinks)
    {
        if (sink != nullptr)
        {
            sink->flush();
        }
    }
}

#if EMBER_ENABLE_LOG

bool is_enabled(Level level, Channel channel)
{
    return level >= s_min_level && channel_enabled(channel);
}

void write(Level level, Channel channel, const char* fmt, ...)
{
    if (!is_enabled(level, channel))
    {
        return;
    }

    va_list args;
    va_start(args, fmt);
    emit(level, channel, fmt, args);
    va_end(args);
}

    #define EMBER_DEFINE_LOG_LEVEL(function, level)          \
        void function(Channel channel, const char* fmt, ...) \
        {                                                    \
            if (!is_enabled(level, channel))                 \
            {                                                \
                return;                                      \
            }                                                \
            va_list args;                                    \
            va_start(args, fmt);                             \
            emit(level, channel, fmt, args);                 \
            va_end(args);                                    \
        }
EMBER_DEFINE_LOG_LEVEL(trace, Level::Trace)
EMBER_DEFINE_LOG_LEVEL(info, Level::Info)
EMBER_DEFINE_LOG_LEVEL(warning, Level::Warning)
EMBER_DEFINE_LOG_LEVEL(error, Level::Error)
    #undef EMBER_DEFINE_LOG_LEVEL

#endif // EMBER_ENABLE_LOG

} // namespace ember::log
