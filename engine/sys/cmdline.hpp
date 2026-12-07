// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: cmdline.hpp
// Brief: The command line: main()'s arguments, saved once and queried by flag name (system.md §2.3).
//
// game::run and the unit-test runner call init() first thing in main. Every query scans from
// argv[0]: PCSX2's -gameargs passes the arguments with no program name first. When a flag
// appears more than once, the last one wins. Main thread only; nothing is copied, so the
// arguments must outlive every query (main's do).
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::sys::cmdline
{

// Saves the arguments the queries scan. Calling it again replaces them (the unit tests do).
void init(int count, const char* const* values);

// What init() saved: 0 and null before it.
int arg_count();
const char* const* args();

// Whether `flag` appears ("--log-file").
bool has_flag(const char* flag);

// The argument after the last `flag` ("--data-probe x.bin" gives "x.bin"), or null when the flag
// is absent or last.
const char* flag_value(const char* flag);

// flag_value() as a decimal number ("--frames 120" gives 120), or fallback when the flag is
// absent or last. A value that is not a number gives 0.
u32 flag_u32(const char* flag, u32 fallback);

} // namespace ember::sys::cmdline
