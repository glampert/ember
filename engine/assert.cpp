// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: assert.cpp
// Brief: fatal_error() and assertion failure reporting.
//        The message goes to every log sink, then the program stops. On PC it aborts
//        (debuggers break there, test runs fail). On PS2 the failing thread sleeps forever.
// ================================================================================================

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/sys/thread.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

namespace ember
{
namespace
{

[[noreturn]] EMBER_COLD_FN void halt()
{
#if EMBER_PLATFORM_PS2
    sys::sleep_forever();
#else  // EMBER_PLATFORM_PS2
    std::abort();
#endif // EMBER_PLATFORM_PS2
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
    halt();
}

namespace detail
{

[[noreturn]] EMBER_COLD_FN void assert_failed(const char* kind, const char* expr, const char* file, int line)
{
    log::write_always(log::Level::Fatal, log::Channel::Core, "%s failed: %s (%s:%d)", kind, expr, file, line);
    halt();
}

[[noreturn]] EMBER_COLD_FN void assert_failed_msg(const char* kind, const char* expr, const char* file, int line,
                                                  const char* fmt, ...)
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
