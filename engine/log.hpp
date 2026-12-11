// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: log.hpp
// Brief: Logging with C-style format strings, checked by the compiler, to up to kMaxSinks sinks
//        (stdout is the first, built in), filtered at run time by level and channel. When
//        EMBER_ENABLE_LOG is 0 the functions are empty inline functions: arguments must be free of
//        side effects.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::log
{

enum class Level : u8
{
    Trace,
    Info,
    Warning,
    Error,
    Fatal, // Used by fatal_error() only; always emitted.
};

enum class Channel : u8
{
    Core,
    Mem,
    Sys,
    Fs,
    Iop,
    Input,
    Gfx,
    Renderer,
    Assets,
    Audio,
    Video,
    World,
    Physics,
    Net,
    Test,
    Game,

    Count, // Not a channel.
};

constexpr u32 kChannelCount = static_cast<u32>(Channel::Count);
static_assert(kChannelCount <= 32, "channels are a u32 mask");

const char* level_name(Level level);
const char* channel_name(Channel channel);

// A log destination. Lines arrive fully formatted and without a trailing newline.
class Sink
{
public:
    virtual ~Sink() = default;
    virtual void write(Level level, Channel channel, const char* line) = 0;

    // write_always() calls it after its line (fatal errors, crash reports): whatever the sink
    // buffered reaches its destination now. Other lines never call it.
    virtual void flush() {}
};

constexpr u32 kMaxSinks = 6; // stdout's included
constexpr u32 kMaxLineLength = 1024;

// Adds a sink. Sinks are not owned. Returns false when full.
bool add_sink(Sink* sink);
void remove_sink(Sink* sink);

// stdout is a sink in the first slot from static initialisation, on by default. sys::boot turns it
// off on a PS2 where host: does not answer: a standalone console, where nothing reads stdout and
// every line would still cost an IOP call (core.md §2).
void set_stdout_enabled(bool enabled);
bool stdout_enabled();

namespace detail
{
// The boot's choice: always on PC; on the PS2 only when host: answered (PCSX2's HostFs, ps2link).
bool stdout_wanted(Platform platform, bool host_answered);
} // namespace detail

void write(Level level, Channel channel, const char* fmt, ...) EMBER_PRINTF_FMT(3, 4);
void trace(Channel channel, const char* fmt, ...) EMBER_PRINTF_FMT(2, 3);
void info(Channel channel, const char* fmt, ...) EMBER_PRINTF_FMT(2, 3);
void warning(Channel channel, const char* fmt, ...) EMBER_PRINTF_FMT(2, 3);
void error(Channel channel, const char* fmt, ...) EMBER_PRINTF_FMT(2, 3);

// Runtime filters. A line is emitted when its level is at least the minimum and its channel is
// enabled. Defaults: every channel on; minimum level Trace in Debug builds, Info otherwise.
// write_always() ignores the filters. When logging is compiled out, is_enabled() is always false.
void set_min_level(Level level);
Level min_level();
void set_channel_enabled(Channel channel, bool enabled);
bool channel_enabled(Channel channel);

// Lets a caller skip expensive argument preparation for a line that would be filtered out.
bool is_enabled(Level level, Channel channel);

// Always compiled in: formats and emits one line to every sink, whatever EMBER_ENABLE_LOG says.
// Used by fatal_error() and assertion failures.
void write_always(Level level, Channel channel, const char* fmt, ...) EMBER_PRINTF_FMT(3, 4);

// Empty stubs when logging is disabled.
#if !EMBER_ENABLE_LOG
EMBER_FORCEINLINE void write(Level, Channel, const char*, ...) {}
EMBER_FORCEINLINE void trace(Channel, const char*, ...) {}
EMBER_FORCEINLINE void info(Channel, const char*, ...) {}
EMBER_FORCEINLINE void warning(Channel, const char*, ...) {}
EMBER_FORCEINLINE void error(Channel, const char*, ...) {}
EMBER_FORCEINLINE bool is_enabled(Level, Channel)
{
    return false;
}
#endif // EMBER_ENABLE_LOG

} // namespace ember::log
