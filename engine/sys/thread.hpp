// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: thread.hpp
// Brief: Threads and kernel primitives: Thread, Semaphore, Mutex, ScopedLock, sleeping, the
//        calling thread's id, and the thread priority contract (system.md §1, D-44).
//
// One declaration, one definition per platform: engine/ps2/sys/thread.cpp (EE kernel threads and
// semaphores) and engine/pc/sys/thread.cpp (std::thread; std::mutex + std::condition_variable for
// Semaphore). Mutex is inline here: a binary Semaphore on the PS2, a std::mutex on PC.
// PS2 interrupt handlers and alarms are in engine/ps2/sys/interrupt.hpp.
//
// On PC the standard objects are plain members, so this header includes <thread>, <mutex> and
// <condition_variable>: the one engine header outside engine/pc/sys/ that ember-lint lets include
// them. Code that uses ember::sys still may not use them directly.
//
// The EE kernel does not time-slice: a thread runs only while every thread of higher priority is
// blocked. PC threads time-slice and ignore the priority and the stack given to them.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/types.hpp"

#include <span>

#if EMBER_PLATFORM_PC
    #include <condition_variable>
    #include <mutex>
    #include <thread>
#endif // EMBER_PLATFORM_PC

namespace ember::sys
{

using ThreadId = u64;

// Nonzero, stable for the thread's lifetime and distinct between live threads.
ThreadId current_thread_id();

// The thread priority contract (system.md §1.1). PS2 kernel priorities, lower runs first:
//   HiresPass 0 (shared with ps2sdk's helper thread), Main 1 (where ps2sdk starts main()),
//   Loader 2, Network 3, Save 4, Idle 127.
// Ignored on PC.
enum class ThreadPriority : u8
{
    HiresPass,
    Main,
    Loader,
    Network,
    BackgroundWriter, // sys::Appender's flushes (the log file, the frame log): behind the loader
    Save,             // sys::save's thread: compression and memory card commands, behind every other worker
    Idle,
};

namespace detail
{

// Typed user data through untyped platform code: the typed function pointer is kept as a plain
// function pointer and a per-T invoker casts both back before the call.
using ErasedFn = void (*)();
using Invoker = void (*)(ErasedFn fn, void* user);

template<typename T>
void invoke_typed(ErasedFn fn, void* user)
{
    reinterpret_cast<void (*)(T&)>(fn)(*static_cast<T*>(user));
}

template<typename T>
void* erase_user(T& user)
{
    return const_cast<void*>(static_cast<const void*>(&user));
}

} // namespace detail

// A counting semaphore. Pinned: neither copyable nor movable (the PC mutex cannot move). The
// default constructor is constexpr on PS2, so a static one may be constinit there.
class Semaphore final
{
public:
    Semaphore() = default;
    ~Semaphore() { shutdown(); }

    Semaphore(const Semaphore&) = delete;
    Semaphore& operator=(const Semaphore&) = delete;

    // initial <= max, max >= 1. The name is for the failure log.
    bool init(u32 initial, u32 max, const char* debug_name);
    void shutdown();
    bool valid() const;

    void wait();
    bool try_wait();
    bool wait_for(u32 microseconds); // false on timeout

    void signal(); // signalling past max is an EMBER_ASSERT

    // From an interrupt handler or alarm callback only (PS2 iSignalSema); signal() on PC.
    void signal_from_interrupt();

private:
#if EMBER_PLATFORM_PS2
    s32 m_id = -1;
#else  // EMBER_PLATFORM_PS2
    std::mutex m_mutex;
    std::condition_variable m_available;
    u32 m_count = 0;
    u32 m_max = 0;
    bool m_valid = false;
#endif // EMBER_PLATFORM_PS2
};

// Non-recursive. Debug builds record the owner: re-locking by the owner (a self-deadlock) and
// unlocking from another thread are asserts. On PC both are undefined behaviour for std::mutex,
// so the asserts run before it sees them. The EE kernel has no mutex: a binary semaphore there.
class Mutex final
{
public:
    Mutex() = default;

    Mutex(const Mutex&) = delete;
    Mutex& operator=(const Mutex&) = delete;

    bool init([[maybe_unused]] const char* debug_name)
    {
#if EMBER_ENABLE_ASSERTS
        m_name = debug_name;
#endif // EMBER_ENABLE_ASSERTS

#if EMBER_PLATFORM_PS2
        return m_semaphore.init(1, 1, debug_name);
#else  // EMBER_PLATFORM_PS2
        m_valid = true;
        return true;
#endif // EMBER_PLATFORM_PS2
    }

    void shutdown()
    {
#if EMBER_PLATFORM_PS2
        m_semaphore.shutdown();
#else  // EMBER_PLATFORM_PS2
        m_valid = false;
#endif // EMBER_PLATFORM_PS2
    }

    bool valid() const
    {
#if EMBER_PLATFORM_PS2
        return m_semaphore.valid();
#else  // EMBER_PLATFORM_PS2
        return m_valid;
#endif // EMBER_PLATFORM_PS2
    }

    void lock()
    {
#if EMBER_ENABLE_ASSERTS
        EMBER_ASSERT_MSG(m_owner != current_thread_id(), "Mutex %s: locked again by its owner", m_name);
#endif // EMBER_ENABLE_ASSERTS

#if EMBER_PLATFORM_PS2
        m_semaphore.wait();
#else  // EMBER_PLATFORM_PS2
        EMBER_ASSERT(m_valid);
        m_mutex.lock();
#endif // EMBER_PLATFORM_PS2
        set_owner(current_thread_id());
    }

    bool try_lock()
    {
#if EMBER_PLATFORM_PS2
        if (!m_semaphore.try_wait())
        {
            return false;
        }
#else  // EMBER_PLATFORM_PS2
        EMBER_ASSERT(m_valid);
        if (!m_mutex.try_lock())
        {
            return false;
        }
#endif // EMBER_PLATFORM_PS2
        set_owner(current_thread_id());
        return true;
    }

    void unlock()
    {
#if EMBER_ENABLE_ASSERTS
        EMBER_ASSERT_MSG(m_owner == current_thread_id(), "Mutex %s: unlocked by a thread that does not hold it",
                         m_name);
#endif // EMBER_ENABLE_ASSERTS

        set_owner(0);
#if EMBER_PLATFORM_PS2
        m_semaphore.signal();
#else  // EMBER_PLATFORM_PS2
        m_mutex.unlock();
#endif // EMBER_PLATFORM_PS2
    }

private:
    void set_owner([[maybe_unused]] ThreadId owner)
    {
#if EMBER_ENABLE_ASSERTS
        m_owner = owner;
#endif // EMBER_ENABLE_ASSERTS
    }

#if EMBER_PLATFORM_PS2
    Semaphore m_semaphore;
#else  // EMBER_PLATFORM_PS2
    std::mutex m_mutex;
    bool m_valid = false; // init()..shutdown(), as the PS2's semaphore id
#endif // EMBER_PLATFORM_PS2

#if EMBER_ENABLE_ASSERTS
    // Written only by the holder; read unlocked by lock() and unlock() to compare against the
    // caller. volatile, not atomic: the R5900 has no ll/sc for libatomic to use.
    volatile ThreadId m_owner = 0;
    const char* m_name = nullptr;
#endif // EMBER_ENABLE_ASSERTS
};

class ScopedLock final
{
public:
    explicit ScopedLock(Mutex& mutex)
        : m_mutex{ mutex }
    {
        m_mutex.lock();
    }

    ~ScopedLock() { m_mutex.unlock(); }

    ScopedLock(const ScopedLock&) = delete;
    ScopedLock& operator=(const ScopedLock&) = delete;

private:
    Mutex& m_mutex;
};

// T may be const: a thread that only reads its input.
template<typename T>
struct ThreadDesc
{
    const char* name;
    void (*entry)(T& user);
    T& user;

    // A static alignas(16) array or mem::alloc(Tag::Core, Align16): 16-byte aligned, 4 KiB or
    // more. It must outlive the thread. Ignored on PC.
    std::span<u8> stack;
    ThreadPriority priority;
};

constexpr usize kMinThreadStackBytes = 4096;

// Pinned: neither copyable nor movable (the running thread refers to it). The destructor joins.
class Thread final
{
public:
    Thread() = default;
    ~Thread() { join(); }

    Thread(const Thread&) = delete;
    Thread& operator=(const Thread&) = delete;

    // PS2: returns at once; the thread first runs when every higher-priority thread blocks (a
    // HiresPass thread preempts main before start() returns, a Loader thread waits for main to
    // sleep). PC: returns once the thread is running.
    template<typename T>
    bool start(const ThreadDesc<T>& desc)
    {
        return start_erased(desc.name, &detail::invoke_typed<T>, reinterpret_cast<detail::ErasedFn>(desc.entry),
                            detail::erase_user(desc.user), desc.stack, desc.priority);
    }

    // Waits for the entry function to return and releases the thread. Not from the thread itself.
    void join();
    bool joinable() const;
    ThreadId id() const { return m_id; } // 0 when not started

    // PS2 tracking builds, after join(): bytes at the bottom of the stack never written. 0
    // elsewhere. join() is fatal when the thread wrote into the bottom 1 KiB.
    usize stack_headroom() const { return m_headroom; }

private:
    bool start_erased(const char* name, detail::Invoker invoker, detail::ErasedFn entry, void* user,
                      std::span<u8> stack, ThreadPriority priority);

    static void entry_point(void* self);

    detail::Invoker m_invoker = nullptr;
    detail::ErasedFn m_entry = nullptr;
    void* m_user = nullptr;

    const char* m_name = nullptr;
    std::span<u8> m_stack;
    ThreadId m_id = 0;
    usize m_headroom = 0;

    // PS2: signalled when the entry function returns (the kernel has no join). PC: signalled
    // once the thread has recorded its id.
    Semaphore m_signal;

#if EMBER_PLATFORM_PS2
    s32 m_kernel_id = -1;
#else  // EMBER_PLATFORM_PS2
    std::thread m_thread;
#endif // EMBER_PLATFORM_PS2
};

// PS2: DelayThread, which needs interrupts enabled (never from a handler or under DI). PC:
// std::this_thread::sleep_for. Both sleep at least the time asked.
void sleep_us(u32 microseconds);

// Sleeps the calling thread for good (the fatal halt).
[[noreturn]] void sleep_forever();

#if EMBER_PLATFORM_PS2
// Stops another thread until resumed; false if the kernel refused (no such thread, or the caller).
// The crash report stops the main thread with it when another thread crashed, so main's next frame
// cannot draw over the report (engine/ps2/debug/crash_report.cpp).
bool suspend_thread(ThreadId id);
#endif // EMBER_PLATFORM_PS2

} // namespace ember::sys
