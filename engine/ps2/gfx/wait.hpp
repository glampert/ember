// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: wait.hpp
// Brief: The graphics path's polling wait (PS2 only): every wait on DMA, VIF1, the GIF or the GS
//        goes through it (gs-renderer.md).
//
// With EMBER_ENABLE_GPU_DUMP a wait that outlasts a second is a stall, not slow hardware: a frame's
// drawing takes microseconds to milliseconds, and a second is well inside COP0 Count's 14.6 s
// wrap. The dump (D-52) then shows a microprogram that did not end, a GS packet that never reached
// EOP or a chain that did not finish, while the registers still hold it. Without the switch the
// wait is a plain poll with no deadline.
// ================================================================================================
#pragma once

#include "ember/engine/debug/gpu.hpp"
#include "ember/engine/time/time.hpp"
#include "ember/engine/types.hpp"

namespace ember::gfx
{

template<typename Done>
EMBER_FORCEINLINE void wait_until(Done done, const char* what)
{
#if EMBER_ENABLE_GPU_DUMP
    const u32 start = time::cycles();
    while (!done())
    {
        if (time::cycles() - start >= time::kCyclesPerSecond) [[unlikely]]
        {
            debug::gpu::report_stall(what);
        }
    }
#else  // EMBER_ENABLE_GPU_DUMP
    static_cast<void>(what);
    while (!done())
    {
    }
#endif // EMBER_ENABLE_GPU_DUMP
}

// The same with a deadline in every build, for callers that recover (VRAM capture): false when
// `cycles` passed first.
template<typename Done>
bool wait_until_for(Done done, u32 cycles)
{
    const u32 start = time::cycles();
    while (!done())
    {
        if (time::cycles() - start >= cycles) [[unlikely]]
        {
            return false;
        }
    }
    return true;
}

} // namespace ember::gfx
