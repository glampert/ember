// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: background_writer.cpp
// Brief: The BackgroundWriter's thread and its handshake with main (background_writer.hpp).
//
// The handshake is AsyncReader's: state changes under one Mutex, and each side sleeps on its own
// semaphore, signalled by the other only when it is asleep (both semaphores have a maximum of 1).
// ================================================================================================

#include "ember/engine/sys/background_writer.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/sys/appender.hpp"
#include "ember/engine/time/time.hpp"

namespace ember::sys
{
namespace
{

constexpr u32 kLockRetryUs = 500;

// Microseconds from now to the deadline, at least 1 and at most a second (wait_for's argument is
// a u32 and the waits loop anyway). Cold: a u64 division.
u32 wait_step_us(u64 deadline_ticks)
{
    const u64 now = time::now();
    if (now >= deadline_ticks)
    {
        return 0;
    }

    const u64 us = (deadline_ticks - now) * 1'000'000ull / time::kTicksPerSecond;
    return us == 0 ? 1u : (us > 1'000'000ull ? 1'000'000u : static_cast<u32>(us));
}

} // namespace

BackgroundWriter::~BackgroundWriter()
{
    if (m_running)
    {
        m_lock.lock();
        m_stop = true;
        m_work.signal();
        m_lock.unlock();
        m_thread.join();
    }
}

bool BackgroundWriter::attach(Appender& appender)
{
    if (m_attached == kMaxAppenders)
    {
        return false;
    }

    if (!m_running)
    {
        if (!m_lock.init("background writer lock") || !m_work.init(0, 1, "background writer work") ||
            !m_done.init(0, 1, "background writer done"))
        {
            m_done.shutdown();
            m_work.shutdown();
            m_lock.shutdown();
            return false;
        }

        m_stack = mem::make_unique<u8[]>(mem::Tag::Fs, kStackBytes, mem::Alignment::Align16);
        m_stop = false;
        m_paused = false;
        m_thread_waiting = false;
        m_waiter = false;

        const ThreadDesc<BackgroundWriter> desc{ "background writer", &BackgroundWriter::thread_main, *this,
                                                 std::span<u8>{ m_stack.get(), kStackBytes },
                                                 ThreadPriority::BackgroundWriter };
        if (!m_thread.start(desc))
        {
            m_stack.reset();
            m_done.shutdown();
            m_work.shutdown();
            m_lock.shutdown();
            return false;
        }
        m_running = true;
    }

    for (Appender*& slot : m_slots)
    {
        if (slot == nullptr)
        {
            m_lock.lock();
            slot = &appender;
            m_lock.unlock();
            ++m_attached;
            return true;
        }
    }
    return false;
}

void BackgroundWriter::detach(Appender& appender)
{
    EMBER_ASSERT_MSG(!m_paused, "BackgroundWriter: an appender stopped while the writer is paused");
    wait_idle(appender, 0);

    m_lock.lock();
    for (Appender*& slot : m_slots)
    {
        if (slot == &appender)
        {
            slot = nullptr;
            --m_attached;
        }
    }
    const bool last = m_attached == 0;
    if (last)
    {
        m_stop = true;
        if (m_thread_waiting)
        {
            m_thread_waiting = false;
            m_work.signal();
        }
    }
    m_lock.unlock();

    if (last)
    {
        m_thread.join();
        m_stack.reset();
        m_done.shutdown();
        m_work.shutdown();
        m_lock.shutdown();
        m_running = false;
    }
}

bool BackgroundWriter::lock(u64 deadline_ticks)
{
    if (deadline_ticks == 0)
    {
        m_lock.lock();
        return true;
    }

    // try_lock: a fatal report may run while main is suspended holding the lock.
    while (!m_lock.try_lock())
    {
        if (time::now() >= deadline_ticks)
        {
            return false;
        }
        sleep_us(kLockRetryUs);
    }
    return true;
}

void BackgroundWriter::unlock()
{
    m_lock.unlock();
}

void BackgroundWriter::submit_locked(Appender& appender, const u8* job, u32 bytes, bool forced)
{
    EMBER_ASSERT(!appender.m_pending);

    appender.m_job = job;
    appender.m_job_bytes = bytes;
    appender.m_pending = true;
    ++appender.m_stats.flushes;
    if (forced)
    {
        ++appender.m_stats.forced_flushes;
    }

    if (m_thread_waiting)
    {
        m_thread_waiting = false;
        m_work.signal();
    }
}

bool BackgroundWriter::wait_idle(Appender& appender, u64 deadline_ticks)
{
    for (;;)
    {
        if (!lock(deadline_ticks))
        {
            return false;
        }

        if (!appender.m_pending)
        {
            m_lock.unlock();
            return true;
        }

        m_waiter = true;
        m_lock.unlock();

        if (deadline_ticks == 0)
        {
            m_done.wait();
            continue;
        }

        const u32 step_us = wait_step_us(deadline_ticks);
        if (step_us == 0)
        {
            return false;
        }
        m_done.wait_for(step_us);
    }
}

bool BackgroundWriter::busy()
{
    if (!m_running)
    {
        return false;
    }

    m_lock.lock();
    bool pending = false;
    for (const Appender* slot : m_slots)
    {
        pending = pending || (slot != nullptr && slot->m_pending);
    }
    m_lock.unlock();
    return pending;
}

void BackgroundWriter::set_paused(bool paused)
{
    if (!m_running)
    {
        return;
    }

    m_lock.lock();
    m_paused = paused;
    if (!paused && m_thread_waiting)
    {
        m_thread_waiting = false;
        m_work.signal();
    }
    m_lock.unlock();
}

void BackgroundWriter::thread_main(BackgroundWriter& self)
{
    for (;;)
    {
        self.m_lock.lock();
        if (self.m_stop)
        {
            self.m_lock.unlock();
            return;
        }

        Appender* appender = nullptr;
        if (!self.m_paused)
        {
            for (Appender* slot : self.m_slots)
            {
                if (slot != nullptr && slot->m_pending)
                {
                    appender = slot;
                    break;
                }
            }
        }

        if (appender == nullptr)
        {
            self.m_thread_waiting = true;
            self.m_lock.unlock();
            self.m_work.wait();
            continue;
        }

        const std::span<const u8> job{ appender->m_job, appender->m_job_bytes };
        self.m_lock.unlock();

        // The device call, outside the lock: main keeps appending to its other half meanwhile.
        const u64 started = time::now();
        const bool written = appender->m_target.write(job);
        const u64 took = time::now() - started;

        self.m_lock.lock();
        appender->m_pending = false;
        appender->m_job = nullptr;
        if (written)
        {
            appender->m_stats.bytes_written += job.size();
            const u64 took_us = took * 1'000'000ull / time::kTicksPerSecond;
            const u32 took_us32 = took_us > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<u32>(took_us);
            appender->m_stats.slowest_flush_us =
                took_us32 > appender->m_stats.slowest_flush_us ? took_us32 : appender->m_stats.slowest_flush_us;
        }
        else
        {
            appender->m_failed = true;
        }

        if (self.m_waiter)
        {
            self.m_waiter = false;
            self.m_done.signal();
        }
        self.m_lock.unlock();
    }
}

} // namespace ember::sys
