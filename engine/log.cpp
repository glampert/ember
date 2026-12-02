// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: log.cpp
// Brief: Log formatting and sinks. Lines go to stdout (PCSX2's emulog, a terminal, ps2client)
//        and to every registered sink.
// ================================================================================================

#include "ember/engine/log.hpp"

#include <cstdarg>
#include <cstdio>

namespace ember::log
{
namespace
{

static Sink* s_sinks[kMaxSinks] = {};

void emit(Level level, Channel channel, const char* fmt, va_list args)
{
    char line[kMaxLineLength];
    const int prefix = std::snprintf(line, sizeof(line), "[EMBER] %s %s: ", level_name(level), channel_name(channel));

    if (prefix > 0 && static_cast<usize>(prefix) < sizeof(line))
    {
        std::vsnprintf(line + prefix, sizeof(line) - static_cast<usize>(prefix), fmt, args);
    }

    std::fputs(line, stdout);
    std::fputc('\n', stdout);

    if (level >= Level::Warning)
    {
        std::fflush(stdout);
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
    }
    return "?";
}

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

void write_always(Level level, Channel channel, const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    emit(level, channel, fmt, args);
    va_end(args);
    std::fflush(stdout);
}

#if EMBER_ENABLE_LOG

void write(Level level, Channel channel, const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    emit(level, channel, fmt, args);
    va_end(args);
}

#define EMBER_DEFINE_LOG_LEVEL(function, level)          \
    void function(Channel channel, const char* fmt, ...) \
    {                                                    \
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
