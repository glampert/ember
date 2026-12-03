// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: thread.cpp
// Brief: sys::current_thread_id() on PC: the OS's thread id (macOS pthread_threadid_np, Linux
//        gettid, Windows GetCurrentThreadId), all nonzero for a live thread.
// ================================================================================================

#include "ember/engine/sys/thread.hpp"

#if EMBER_PLATFORM_WINDOWS
    #define WIN32_LEAN_AND_MEAN
    #define NOMINMAX
    #include <windows.h>
#elif EMBER_PLATFORM_MACOS
    #include <pthread.h>
#else // EMBER_PLATFORM_LINUX
    #include <sys/syscall.h>
    #include <unistd.h>
#endif // EMBER_PLATFORM_*

namespace ember::sys
{

ThreadId current_thread_id()
{
#if EMBER_PLATFORM_WINDOWS
    return static_cast<ThreadId>(GetCurrentThreadId());
#elif EMBER_PLATFORM_MACOS
    u64 id = 0;
    pthread_threadid_np(nullptr, &id);
    return id;
#else  // EMBER_PLATFORM_LINUX
    return static_cast<ThreadId>(syscall(SYS_gettid));
#endif // EMBER_PLATFORM_*
}

} // namespace ember::sys
