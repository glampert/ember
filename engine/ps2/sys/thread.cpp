// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: thread.cpp
// Brief: sys::current_thread_id() on PS2: the kernel thread id (the main thread is 1 or more).
// ================================================================================================

#include "ember/engine/sys/thread.hpp"

#include <kernel.h>

namespace ember::sys
{

ThreadId current_thread_id()
{
    // Kernel ids are positive; offset by one so even a hypothetical id 0 stays nonzero.
    return static_cast<ThreadId>(GetThreadId()) + 1;
}

} // namespace ember::sys
