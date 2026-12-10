// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: callstack.hpp
// Brief: The call stack collector (core.md §2, D-51): EMBER_ENABLE_CALLSTACK, PS2 only. With the
//        switch off (Release by default, and always on PC) the functions are empty inline stubs, so
//        callers need no #if.
//
//   usize frames[debug::kMaxCallstackFrames];
//   const u32 count = debug::capture_callstack(frames);
//   debug::log_callstack({ frames, count }); // or debug::log_callstack() to do both
//
// Frames are EE addresses of the call instructions, innermost first; resolve them against the same
// build's ELF (ember-run does it from the log, or mips64r5900el-ps2-elf-addr2line -f -C -e <elf>).
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

#include <span>

namespace ember::debug
{

// Deep enough for recursive paths without making a caller's array matter on its stack.
constexpr u32 kMaxCallstackFrames = 32;

#if EMBER_ENABLE_CALLSTACK

namespace detail
{
// Walks from a (pc, $sp) pair of a live frame over the program's code and the EE's RAM.
u32 walk_callstack(usize pc, usize sp, std::span<usize> frames);

// The same from a CPU exception's registers, where the faulting function may have no frame
// (mips_unwind.hpp, walk_fault).
u32 walk_fault_callstack(usize pc, usize sp, usize ra, std::span<usize> frames);
} // namespace detail

// Writes the callers of the function this is written in, innermost first, and returns how many
// (fewer than frames.size() when the walk meets a frame it cannot decode: it never guesses).
//
// always_inline is load-bearing (quake2-ps2): it puts the (pc, $sp) pair in the caller's frame,
// which the unwinder can always decode, since the caller is about to call the walker and so opened a
// frame and spilled $ra. With a body of its own GCC turned it into a frameless leaf whose $sp
// belonged to a frame further up, which unwinds to nonsense. $sp does not move again in the caller
// (-Wvla rules out dynamic stack arrays), and the label gives a pc no clone or split can move.
EMBER_FORCEINLINE u32 capture_callstack(std::span<usize> frames)
{
    usize sp = 0;
    usize pc = 0;
    asm volatile("move %0, $sp \n\t"
                 "la   %1, 1f  \n\t"
                 "1:"
                 : "=r"(sp), "=r"(pc));

    // The walk must return here, never be a tail call: at -O2 GCC turned `return capture(...)` into
    // `j walk_callstack` from a function that then never spilled $ra, and the walk could not decode
    // its frame (one frame, from the function before it). Using the result after the call forbids
    // the sibling call.
    u32 count = detail::walk_callstack(pc, sp, frames);
    asm volatile("" : "+r"(count));
    return count;
}

// Logs the frames at the Fatal level, through every sink (log::write_always): a "call stack:" line,
// one "#N 0x00123456" line per frame (the form ember-run symbolizes), and a note when the walk
// found nothing or filled the array.
EMBER_COLD_FN void log_callstack(std::span<const usize> frames);

// Captures and logs the stack of whoever calls this.
EMBER_COLD_FN void log_callstack();

#else // EMBER_ENABLE_CALLSTACK

EMBER_FORCEINLINE u32 capture_callstack(std::span<usize> /*frames*/)
{
    return 0;
}

EMBER_FORCEINLINE void log_callstack(std::span<const usize> /*frames*/) {}
EMBER_FORCEINLINE void log_callstack() {}

#endif // EMBER_ENABLE_CALLSTACK

} // namespace ember::debug
