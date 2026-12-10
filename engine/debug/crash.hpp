// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: crash.hpp
// Brief: Crash reports (core.md §2, D-51), PS2 only: EE CPU exceptions (EMBER_ENABLE_EXCEPTION_HANDLER)
//        and fatal errors and failed asserts, reported with the call stack (EMBER_ENABLE_CALLSTACK)
//        to every log sink and on the debug screen (EMBER_ENABLE_DEBUG_SCREEN).
//
// A report goes to the log as FATAL lines ("#N 0x00123456" per frame, the form ember-run
// symbolizes) and always ends with a "crash report end" line, then shows on the screen in red and
// the thread sleeps for good.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

#include <span>

namespace ember::debug
{

// Whether this build reports crashes beyond the plain FATAL line (any of the three switches).
constexpr bool kCrashReports = EMBER_ENABLE_EXCEPTION_HANDLER || EMBER_ENABLE_CALLSTACK || EMBER_ENABLE_DEBUG_SCREEN;

// The last line of every fatal report: ember-run reads the log until it.
constexpr const char* kCrashReportEnd = "crash report end";

#if EMBER_ENABLE_EXCEPTION_HANDLER || EMBER_ENABLE_CALLSTACK || EMBER_ENABLE_DEBUG_SCREEN

// First thing in main (game::run and the test runner's main): records the main thread, which a
// report from another thread stops so its next frame cannot draw over the report, and with
// EMBER_ENABLE_EXCEPTION_HANDLER installs the EE's level 1 exception handlers (libeedebug).
EMBER_COLD_FN void install_crash_handlers();

namespace detail
{
// The fatal path's report (engine/assert.cpp), after the message's FATAL line: the frames, the
// screen, the end line, then the thread sleeps. A fatal error raised while reporting one only halts.
[[noreturn]] EMBER_COLD_FN void report_fatal(const char* message, std::span<const usize> frames);
} // namespace detail

#else

EMBER_FORCEINLINE void install_crash_handlers() {}

#endif

} // namespace ember::debug
