// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: thread.cpp
// Brief: Threads and semaphores on PC (engine/sys/thread.hpp): std::thread, and a counting
//        semaphore from std::mutex + std::condition_variable (no <semaphore>: libc++ marks it
//        unavailable before macOS 11). The calling thread's id is the OS's (macOS
//        pthread_threadid_np, Linux gettid, Windows GetCurrentThreadId), nonzero for a live thread.
//
// The standard objects are members of Semaphore and Thread (engine/sys/thread.hpp). PC threads
// time-slice: the priority and the caller's stack are ignored.
// ================================================================================================

#include "ember/engine/sys/thread.hpp"

#include "ember/engine/assert.hpp"

#include <chrono>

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

// ------------------------------------------------------------------------------------------------
// ThreadId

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

// ------------------------------------------------------------------------------------------------
// Semaphore

bool Semaphore::init(u32 initial, u32 max, [[maybe_unused]] const char* debug_name)
{
    EMBER_ASSERT_MSG(!valid(), "Semaphore %s: initialized twice", debug_name);
    EMBER_ASSERT_MSG(max >= 1 && initial <= max, "Semaphore %s: initial %u, max %u", debug_name, initial, max);

    m_count = initial;
    m_max = max;
    m_valid = true;
    return true;
}

void Semaphore::shutdown()
{
    m_valid = false;
}

bool Semaphore::valid() const
{
    return m_valid;
}

void Semaphore::wait()
{
    EMBER_ASSERT(valid());
    std::unique_lock lock{ m_mutex };
    m_available.wait(lock, [this] { return m_count > 0; });
    --m_count;
}

bool Semaphore::try_wait()
{
    EMBER_ASSERT(valid());
    const std::lock_guard lock{ m_mutex };
    if (m_count == 0)
    {
        return false;
    }
    --m_count;
    return true;
}

bool Semaphore::wait_for(u32 microseconds)
{
    EMBER_ASSERT(valid());
    std::unique_lock lock{ m_mutex };
    if (!m_available.wait_for(lock, std::chrono::microseconds{ microseconds }, [this] { return m_count > 0; }))
    {
        return false;
    }
    --m_count;
    return true;
}

void Semaphore::signal()
{
    EMBER_ASSERT(valid());
    {
        const std::lock_guard lock{ m_mutex };
        EMBER_ASSERT_MSG(m_count < m_max, "Semaphore signalled past its maximum (%u)", m_max);
        ++m_count;
    }
    m_available.notify_one();
}

void Semaphore::signal_from_interrupt()
{
    signal();
}

// ------------------------------------------------------------------------------------------------
// Thread

bool Thread::start_erased(const char* name, detail::Invoker invoker, detail::ErasedFn entry, void* user,
                          std::span<u8> /*stack*/, ThreadPriority /*priority*/)
{
    EMBER_ASSERT_MSG(!joinable(), "Thread %s: started twice", name);

    m_invoker = invoker;
    m_entry = entry;
    m_user = user;
    m_name = name;
    m_headroom = 0;

    if (!m_signal.init(0, 1, name))
    {
        return false;
    }

    m_thread = std::thread{ &Thread::entry_point, this };

    // The thread records its id before the entry runs, so id() matches current_thread_id().
    m_signal.wait();
    return true;
}

void Thread::entry_point(void* self)
{
    Thread* thread = static_cast<Thread*>(self);
    thread->m_id = current_thread_id();
    thread->m_signal.signal();
    thread->m_invoker(thread->m_entry, thread->m_user);
}

void Thread::join()
{
    if (!joinable())
    {
        return;
    }

    EMBER_ASSERT_MSG(current_thread_id() != m_id, "Thread %s: joined from itself", m_name);
    m_thread.join();

    m_signal.shutdown();
    m_id = 0;
}

bool Thread::joinable() const
{
    return m_thread.joinable();
}

// ------------------------------------------------------------------------------------------------
// Sleeping

void sleep_us(u32 microseconds)
{
    std::this_thread::sleep_for(std::chrono::microseconds{ microseconds });
}

void sleep_forever()
{
    for (;;)
    {
        std::this_thread::sleep_for(std::chrono::hours{ 1 });
    }
}

} // namespace ember::sys
