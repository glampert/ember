// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: thread.cpp
// Brief: Threads and semaphores on the EE kernel (engine/sys/thread.hpp).
//
// - Threads get gp = &_gp: Ember builds with -G0, but SDK code may address small data through $gp.
// - The kernel has no join. The entry trampoline signals a semaphore when the entry returns, and
//   join() then terminates and deletes the thread: when the joiner outranks it, the thread is
//   still READY between that signal and its ExitThread(), and DeleteThread() refuses a thread
//   that is not dormant.
// - Tracking builds paint thread stacks with the main stack's pattern (engine/ps2/mem/heap.cpp)
//   and check the bottom 1 KiB at join().
// ================================================================================================

#include "ember/engine/sys/thread.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"

#include <delaythread.h>
#include <kernel.h>

extern "C"
{
// No extern "C" guard of its own.
#include <kernel_util.h>
}

namespace ember::sys
{
namespace
{

// Indexed by ThreadPriority. ps2sdk's InitThread puts main() at 1; its helper thread is at 0.
constexpr s32 kKernelPriorities[] = { 0, 1, 2, 3, 4, 5, 127 };
static_assert(array_length(kKernelPriorities) == static_cast<int>(ThreadPriority::Idle) + 1);

#if EMBER_ENABLE_MEM_TRACKING
constexpr u32 kStackPattern = 0x57AC57ACu; // the main stack's (engine/ps2/mem/heap.cpp)
constexpr usize kStackGuardBytes = 1024;
#endif // EMBER_ENABLE_MEM_TRACKING

// TimerUSec2BusClock, which DelayThread uses, overflows from 30 s: sleep in shorter steps.
constexpr u32 kMaxDelayStepUs = 1'000'000;

} // namespace

// ------------------------------------------------------------------------------------------------
// ThreadId

ThreadId current_thread_id()
{
    // Kernel ids are positive; offset by one so even a hypothetical id 0 stays nonzero.
    return static_cast<ThreadId>(GetThreadId()) + 1;
}

// ------------------------------------------------------------------------------------------------
// Semaphore

bool Semaphore::init(u32 initial, u32 max, const char* debug_name)
{
    EMBER_ASSERT_MSG(!valid(), "Semaphore %s: initialized twice", debug_name);
    EMBER_ASSERT_MSG(max >= 1 && initial <= max && max <= 0x7FFFFFFFu, "Semaphore %s: initial %u, max %u", debug_name,
                     initial, max);

    ee_sema_t sema{};
    sema.init_count = static_cast<int>(initial);
    sema.max_count = static_cast<int>(max);

    const s32 id = CreateSema(&sema);
    if (id < 0)
    {
        log::error(log::Channel::Sys, "Semaphore %s: CreateSema failed (%d)", debug_name, id);
        return false;
    }

    m_id = id;
    return true;
}

void Semaphore::shutdown()
{
    if (m_id >= 0)
    {
        DeleteSema(m_id);
        m_id = -1;
    }
}

bool Semaphore::valid() const
{
    return m_id >= 0;
}

void Semaphore::wait()
{
    EMBER_ASSERT(valid());
    [[maybe_unused]] const s32 result = WaitSema(m_id);
    EMBER_ASSERT_MSG(result >= 0, "WaitSema(%d) failed (%d)", m_id, result);
}

bool Semaphore::try_wait()
{
    EMBER_ASSERT(valid());
    return PollSema(m_id) >= 0;
}

bool Semaphore::wait_for(u32 microseconds)
{
    EMBER_ASSERT(valid());

    // A T2 alarm releases the wait (iReleaseWaitThread), and WaitSema then returns an error.
    u64 timeout = microseconds;
    return WaitSemaEx(m_id, 1, &timeout) >= 0;
}

void Semaphore::signal()
{
    EMBER_ASSERT(valid());
    [[maybe_unused]] const s32 result = SignalSema(m_id);
    EMBER_ASSERT_MSG(result >= 0, "SignalSema(%d) failed (%d): past its maximum?", m_id, result);
}

void Semaphore::signal_from_interrupt()
{
    iSignalSema(m_id);
}

// ------------------------------------------------------------------------------------------------
// Thread

bool Thread::start_erased(const char* name, detail::Invoker invoker, detail::ErasedFn entry, void* user,
                          std::span<u8> stack, ThreadPriority priority)
{
    EMBER_ASSERT_MSG(!joinable(), "Thread %s: started twice", name);
    EMBER_ASSERT_MSG((reinterpret_cast<usize>(stack.data()) & 15) == 0 && stack.size() >= kMinThreadStackBytes &&
                         (stack.size() & 15) == 0,
                     "Thread %s: the stack must be 16-byte aligned, a multiple of 16 and >= %zu bytes (got %p, %zu)",
                     name, kMinThreadStackBytes, static_cast<void*>(stack.data()), stack.size());

    m_invoker = invoker;
    m_entry = entry;
    m_user = user;
    m_name = name;
    m_stack = stack;
    m_headroom = 0;

    if (!m_signal.init(0, 1, name))
    {
        return false;
    }

#if EMBER_ENABLE_MEM_TRACKING
    u32* words = static_cast<u32*>(static_cast<void*>(stack.data())); // 16-byte aligned (asserted)
    for (usize i = 0; i < stack.size() / 4; ++i)
    {
        words[i] = kStackPattern;
    }
#endif // EMBER_ENABLE_MEM_TRACKING

    ee_thread_t thread{};
    thread.func = reinterpret_cast<void*>(&Thread::entry_point);
    thread.stack = stack.data();
    thread.stack_size = static_cast<int>(stack.size());
    thread.gp_reg = &_gp;
    thread.initial_priority = kKernelPriorities[static_cast<u32>(priority)];

    const s32 id = CreateThread(&thread);
    if (id < 0)
    {
        log::error(log::Channel::Sys, "Thread %s: CreateThread failed (%d)", name, id);
        m_signal.shutdown();
        return false;
    }

    m_kernel_id = id;
    m_id = static_cast<ThreadId>(id) + 1; // as current_thread_id()

    // A thread that outranks the caller runs inside StartThread: everything it reads is set.
    if (StartThread(id, this) < 0)
    {
        log::error(log::Channel::Sys, "Thread %s: StartThread failed", name);
        DeleteThread(id);
        m_signal.shutdown();
        m_kernel_id = -1;
        m_id = 0;
        return false;
    }

    return true;
}

void Thread::entry_point(void* self)
{
    Thread* thread = static_cast<Thread*>(self);
    thread->m_invoker(thread->m_entry, thread->m_user);
    thread->m_signal.signal();
    ExitThread();
}

void Thread::join()
{
    if (!joinable())
    {
        return;
    }

    EMBER_ASSERT_MSG(current_thread_id() != m_id, "Thread %s: joined from itself", m_name);
    m_signal.wait();

    // Dormant already if it ran on to ExitThread(); READY if the caller outranks it.
    TerminateThread(m_kernel_id);
    [[maybe_unused]] const s32 deleted = DeleteThread(m_kernel_id);
    EMBER_ASSERT_MSG(deleted >= 0, "Thread %s: DeleteThread failed (%d)", m_name, deleted);

    m_signal.shutdown();
    m_kernel_id = -1;
    m_id = 0;

#if EMBER_ENABLE_MEM_TRACKING
    const volatile u32* words = static_cast<const volatile u32*>(static_cast<void*>(m_stack.data()));
    usize untouched = 0;
    while (untouched < m_stack.size() / 4 && words[untouched] == kStackPattern)
    {
        ++untouched;
    }

    m_headroom = untouched * 4;
    if (m_headroom < kStackGuardBytes) [[unlikely]]
    {
        fatal_error("Thread %s: its stack (%zu bytes at %p) overflowed into its bottom guard", m_name, m_stack.size(),
                    static_cast<void*>(m_stack.data()));
    }
#endif // EMBER_ENABLE_MEM_TRACKING
}

bool Thread::joinable() const
{
    return m_kernel_id >= 0;
}

// ------------------------------------------------------------------------------------------------
// Sleeping

void sleep_us(u32 microseconds)
{
    while (microseconds > 0)
    {
        const u32 step = microseconds < kMaxDelayStepUs ? microseconds : kMaxDelayStepUs;
        [[maybe_unused]] const s32 result = DelayThread(static_cast<s32>(step));
        EMBER_ASSERT_MSG(result >= 0, "sleep_us: DelayThread failed (0x%08x); interrupts disabled?",
                         static_cast<u32>(result));
        microseconds -= step;
    }
}

void sleep_forever()
{
    for (;;)
    {
        SleepThread();
    }
}

bool suspend_thread(ThreadId id)
{
    // ThreadIds are kernel ids plus one (current_thread_id).
    return id != 0 && SuspendThread(static_cast<s32>(id - 1)) >= 0;
}

} // namespace ember::sys
