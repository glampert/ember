// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: thread.hpp
// Brief: The calling thread's id: enough for owner-thread checks (the heap's) ahead of M2's
//        threading module (Thread, Semaphore, Mutex, ...), which will live next to it.
//
// One declaration, one definition per platform (engine/ps2/sys/thread.cpp: the kernel's
// GetThreadId; engine/pc/sys/thread.cpp: the OS thread id).
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::sys
{

using ThreadId = u64;

// Nonzero, stable for the thread's lifetime and distinct between live threads.
ThreadId current_thread_id();

} // namespace ember::sys
