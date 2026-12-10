// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: assert.cpp
// Brief: fatal_error() and assertion failure reporting.
//        The message goes to every log sink, then the program stops. On PC it aborts
//        (debuggers break there, test runs fail). On PS2 the failing thread sleeps forever, after
//        the crash report (engine/debug/crash.hpp) when the build has one: the call stack in the
//        log and the report on the debug screen. Either way the last log line is
//        "crash report end".
// ================================================================================================

#include "ember/engine/assert.hpp"
#include "ember/engine/debug/callstack.hpp"
#include "ember/engine/debug/crash.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/sys/thread.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

namespace ember
{
namespace
{

// The message's FATAL line is logged; frames were captured in the fatal function's own frame, so
// the first is the call into it.
[[noreturn]] EMBER_COLD_FN void halt(const char* message, std::span<const usize> frames)
{
#if EMBER_ENABLE_EXCEPTION_HANDLER || EMBER_ENABLE_CALLSTACK || EMBER_ENABLE_DEBUG_SCREEN
    debug::detail::report_fatal(message, frames);
#else
    static_cast<void>(message);
    static_cast<void>(frames);
    log::write_always(log::Level::Fatal, log::Channel::Core, "%s", debug::kCrashReportEnd);

    #if EMBER_PLATFORM_PS2
    sys::sleep_forever();
    #else  // EMBER_PLATFORM_PS2
    std::abort();
    #endif // EMBER_PLATFORM_PS2
#endif
}

} // namespace

[[noreturn]] EMBER_COLD_FN void fatal_error(const char* fmt, ...)
{
    char message[log::kMaxLineLength];
    va_list args;

    va_start(args, fmt);
    std::vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);

    log::write_always(log::Level::Fatal, log::Channel::Core, "%s", message);

    usize frames[debug::kMaxCallstackFrames];
    const u32 count = debug::capture_callstack(frames);
    halt(message, { frames, count });
}

namespace detail
{

[[noreturn]] EMBER_COLD_FN void assert_failed(const char* kind, const char* expr, const char* file, int line)
{
    char message[log::kMaxLineLength];
    std::snprintf(message, sizeof(message), "%s failed: %s (%s:%d)", kind, expr, file, line);
    log::write_always(log::Level::Fatal, log::Channel::Core, "%s", message);

    usize frames[debug::kMaxCallstackFrames];
    const u32 count = debug::capture_callstack(frames);
    halt(message, { frames, count });
}

[[noreturn]] EMBER_COLD_FN void assert_failed_msg(const char* kind, const char* expr, const char* file, int line,
                                                  const char* fmt, ...)
{
    // One buffer, the prefix then the message, to keep a small thread stack's share small.
    char message[log::kMaxLineLength];
    const int prefix = std::snprintf(message, sizeof(message), "%s failed: %s (%s:%d): ", kind, expr, file, line);
    if (prefix > 0 && static_cast<usize>(prefix) < sizeof(message))
    {
        va_list args;
        va_start(args, fmt);
        std::vsnprintf(message + prefix, sizeof(message) - static_cast<usize>(prefix), fmt, args);
        va_end(args);
    }

    log::write_always(log::Level::Fatal, log::Channel::Core, "%s", message);

    usize frames[debug::kMaxCallstackFrames];
    const u32 count = debug::capture_callstack(frames);
    halt(message, { frames, count });
}

} // namespace detail
} // namespace ember
