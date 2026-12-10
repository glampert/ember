// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: callstack.cpp
// Brief: The call stack collector on the EE (engine/debug/callstack.hpp, EMBER_ENABLE_CALLSTACK):
//        the shared prologue-scanning unwinder (mips_unwind.hpp) over the program's code and RAM.
//
// Derived from quake2-ps2: src/ps2/debug/stack_trace.cpp (PrintStackTrace's form) and
// doom3-bfg-ps2: src/ps2/debug/stack_trace.cpp (LogStackFrames). The stack image spans the RAM from
// the start of the program to the top of the main stack, where every thread stack lives (static
// arrays or the heap), so a smashed $sp ends the walk instead of faulting.
// ================================================================================================

#include "ember/engine/debug/callstack.hpp"

#include "ember/engine/debug/mips_unwind.hpp"
#include "ember/engine/log.hpp"

#include <kernel.h>

#if EMBER_ENABLE_CALLSTACK

// The program's code (engine/ps2/linkfile.ld) and the main stack's size (-Wl,--defsym, cmake).
extern "C" ember::u8 _ftext[];
extern "C" ember::u8 _etext[];
extern "C" ember::u8 _stack_size[];

namespace ember::debug
{
namespace
{

MemoryImage code_image()
{
    const u32 begin = reinterpret_cast<u32>(_ftext);
    const u32 end = reinterpret_cast<u32>(_etext);
    return MemoryImage{ begin, std::span<const u32>{ static_cast<const u32*>(static_cast<const void*>(_ftext)),
                                                     (end - begin) / 4u } };
}

// From the program up to the top of RAM, which the kernel gives the main stack: EndOfHeap() is the
// stack's bottom.
MemoryImage stack_image()
{
    const u32 begin = reinterpret_cast<u32>(_ftext);
    const u32 end = reinterpret_cast<u32>(EndOfHeap()) + reinterpret_cast<u32>(_stack_size);
    return MemoryImage{ begin, std::span<const u32>{ static_cast<const u32*>(static_cast<const void*>(_ftext)),
                                                     (end - begin) / 4u } };
}

} // namespace

namespace detail
{

u32 walk_callstack(usize pc, usize sp, std::span<usize> frames)
{
    // usize is u32 on the EE: the frames are the walker's own type.
    return walk_stack(code_image(), stack_image(), pc, sp, frames);
}

u32 walk_fault_callstack(usize pc, usize sp, usize ra, std::span<usize> frames)
{
    return walk_fault(code_image(), stack_image(), pc, sp, ra, frames);
}

} // namespace detail

EMBER_COLD_FN void log_callstack(std::span<const usize> frames)
{
    log::write_always(log::Level::Fatal, log::Channel::Core, "call stack, innermost first:");
    u32 index = 0;
    for (const usize frame : frames)
    {
        log::write_always(log::Level::Fatal, log::Channel::Core, "#%u 0x%08x", index, frame);
        ++index;
    }

    if (frames.empty())
    {
        log::write_always(log::Level::Fatal, log::Channel::Core, "call stack: none (could not unwind)");
    }
    else if (frames.size() >= kMaxCallstackFrames)
    {
        log::write_always(log::Level::Fatal, log::Channel::Core, "call stack: truncated at %u frames",
                          kMaxCallstackFrames);
    }
}

EMBER_COLD_FN void log_callstack()
{
    usize frames[kMaxCallstackFrames];
    const u32 count = capture_callstack(frames);
    log_callstack({ frames, count });
}

} // namespace ember::debug

#endif // EMBER_ENABLE_CALLSTACK
