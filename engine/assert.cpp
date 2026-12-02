// ================================================================================================
// File: engine/assert.cpp
// Brief: fatal_error() and assertion failure reporting.
// License: MIT OR Apache-2.0
//
// M0 behaviour: the message goes to every log sink, then the program stops. On PC it aborts
// (debuggers break there, test runs fail). On PS2 the main thread sleeps forever; the fatal
// screen and crash report arrive with milestone M2 (docs/roadmap.md).
// ================================================================================================
#include "ember/engine/assert.h"
#include "ember/engine/log.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

#if EMBER_PLATFORM_PS2
    #include <kernel.h>
#endif

namespace ember
{
namespace
{

[[noreturn]] void halt()
{
#if EMBER_PLATFORM_PS2
    for (;;)
    {
        SleepThread();
    }
#else
    std::abort();
#endif
}

} // namespace

void fatal_error(const char* fmt, ...)
{
    char message[log::kMaxLineLength];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);

    log::write_always(log::Level::Fatal, log::Channel::Core, "%s", message);
    halt();
}

namespace detail
{

void assert_failed(const char* kind, const char* expr, const char* file, int line)
{
    log::write_always(log::Level::Fatal, log::Channel::Core, "%s failed: %s (%s:%d)", kind, expr, file, line);
    halt();
}

void assert_failed_msg(const char* kind, const char* expr, const char* file, int line, const char* fmt, ...)
{
    char message[log::kMaxLineLength];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);

    log::write_always(log::Level::Fatal, log::Channel::Core, "%s failed: %s (%s:%d): %s", kind, expr, file, line,
                      message);
    halt();
}

} // namespace detail
} // namespace ember
