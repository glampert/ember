// ================================================================================================
// File: engine/log.h
// Brief: Logging with C-style format strings, checked by the compiler. When EMBER_ENABLE_LOG is 0
//        the functions are empty inline functions: arguments must be free of side effects.
// License: MIT OR Apache-2.0
// ================================================================================================
#pragma once

#include "ember/engine/types.h"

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
};

const char* level_name(Level level);
const char* channel_name(Channel channel);

// A log destination. Lines arrive fully formatted and without a trailing newline.
class Sink
{
public:
    virtual ~Sink() = default;
    virtual void write(Level level, Channel channel, const char* line) = 0;
};

constexpr u32 kMaxSinks = 4;
constexpr u32 kMaxLineLength = 1024;

// Adds a sink in addition to stdout. Sinks are not owned. Returns false when full.
bool add_sink(Sink* sink);
void remove_sink(Sink* sink);

#if EMBER_ENABLE_LOG
void write(Level level, Channel channel, const char* fmt, ...) EMBER_PRINTF_FMT(3, 4);
void trace(Channel channel, const char* fmt, ...) EMBER_PRINTF_FMT(2, 3);
void info(Channel channel, const char* fmt, ...) EMBER_PRINTF_FMT(2, 3);
void warning(Channel channel, const char* fmt, ...) EMBER_PRINTF_FMT(2, 3);
void error(Channel channel, const char* fmt, ...) EMBER_PRINTF_FMT(2, 3);
#else
EMBER_FORCEINLINE void write(Level, Channel, const char*, ...) EMBER_PRINTF_FMT(3, 4);
EMBER_FORCEINLINE void trace(Channel, const char*, ...) EMBER_PRINTF_FMT(2, 3);
EMBER_FORCEINLINE void info(Channel, const char*, ...) EMBER_PRINTF_FMT(2, 3);
EMBER_FORCEINLINE void warning(Channel, const char*, ...) EMBER_PRINTF_FMT(2, 3);
EMBER_FORCEINLINE void error(Channel, const char*, ...) EMBER_PRINTF_FMT(2, 3);
EMBER_FORCEINLINE void write(Level, Channel, const char*, ...) {}
EMBER_FORCEINLINE void trace(Channel, const char*, ...) {}
EMBER_FORCEINLINE void info(Channel, const char*, ...) {}
EMBER_FORCEINLINE void warning(Channel, const char*, ...) {}
EMBER_FORCEINLINE void error(Channel, const char*, ...) {}
#endif

// Always compiled in: formats and emits one line to every sink, whatever EMBER_ENABLE_LOG says.
// Used by fatal_error() and assertion failures.
void write_always(Level level, Channel channel, const char* fmt, ...) EMBER_PRINTF_FMT(3, 4);

} // namespace ember::log
