// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: background_writer.hpp
// Brief: The one thread that writes every Appender's flushes (engine/sys/appender.hpp), at
//        ThreadPriority::BackgroundWriter: behind main, the loader and the network thread.
//
// - Started by the first Appender::start and joined by the last Appender::stop: a run that
//   appends nothing has no thread and no stack.
// - Jobs from different appenders run one after another, oldest slot first; each is one
//   AppendTarget::write of a whole half.
// - The thread never logs or allocates: a failed write marks its appender, which main reports.
// - Locks taken on a fatal path have a deadline: main may have been suspended holding one.
// ================================================================================================
#pragma once

#include "ember/engine/mem/mem.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::sys
{

class Appender;

class BackgroundWriter final
{
public:
    static constexpr u32 kMaxAppenders = 4;
    static constexpr u32 kStackBytes = 8 * 1024;

    BackgroundWriter() = default;
    ~BackgroundWriter();

    BackgroundWriter(const BackgroundWriter&) = delete;
    BackgroundWriter& operator=(const BackgroundWriter&) = delete;

    // Main. attach takes a slot, starting the thread for the first; false when the table is full or
    // the thread did not start. detach waits for the appender's job, frees the slot and joins the
    // thread after the last.
    bool attach(Appender& appender);
    void detach(Appender& appender);

    // Takes the writer's lock: blocking when deadline_ticks is 0, else until time::now() passes it.
    bool lock(u64 deadline_ticks);
    void unlock();

    // Under the lock: queues the appender's job and wakes the thread if it sleeps.
    void submit_locked(Appender& appender, const u8* job, u32 bytes, bool forced);

    // Until the appender has no job (true), or the deadline passes (false). 0: no deadline.
    bool wait_idle(Appender& appender, u64 deadline_ticks);

    bool busy();
    ThreadId thread_id() const { return m_thread.id(); }
    std::span<Appender* const> slots() const { return m_slots; }

    void set_paused(bool paused);

private:
    static void thread_main(BackgroundWriter& self);

    Appender* m_slots[kMaxAppenders] = {};
    u32 m_attached = 0;

    Mutex m_lock;
    Semaphore m_work; // the thread sleeps on it
    Semaphore m_done; // a waiter in wait_idle sleeps on it
    Thread m_thread;
    mem::UniquePtr<u8[]> m_stack;

    // Under m_lock.
    bool m_running = false;
    bool m_stop = false;
    bool m_paused = false;
    bool m_thread_waiting = false;
    bool m_waiter = false;
};

// The one instance (engine/sys/appender.cpp).
BackgroundWriter& background_writer();

} // namespace ember::sys
