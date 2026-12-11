// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: appender.cpp
// Brief: The Appender's double buffer and flush policy (appender.hpp), and the one
//        BackgroundWriter every appender shares.
// ================================================================================================

#include "ember/engine/sys/appender.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/sys/background_writer.hpp"
#include "ember/engine/sys/fs/async_reader.hpp"
#include "ember/engine/time/time.hpp"

#include <cstring>

namespace ember::sys
{
namespace
{

constexpr u32 kHalfAlignment = 64; // fileXio DMAs from the halves
constexpr u32 kMinHalfBytes = 256;
constexpr u32 kStopTimeoutMs = 10'000;

static BackgroundWriter s_writer;

u32 round_up_half(u32 bytes)
{
    const u32 at_least = bytes < kMinHalfBytes ? kMinHalfBytes : bytes;
    return (at_least + kHalfAlignment - 1) & ~(kHalfAlignment - 1);
}

u64 deadline_after_ms(u32 timeout_ms)
{
    return time::now() + time::ms_to_ticks(timeout_ms);
}

} // namespace

BackgroundWriter& background_writer()
{
    return s_writer;
}

namespace detail
{

FlushDecision decide_flush(const FlushInputs& in)
{
    if (in.in_flight || in.filled == 0 || in.capacity == 0)
    {
        return FlushDecision::Wait;
    }

    // 7/8 full: the next lines would be dropped if this waited any longer.
    if (static_cast<u64>(in.filled) * 8u >= static_cast<u64>(in.capacity) * 7u)
    {
        return in.yields_to_loader && in.loader_busy ? FlushDecision::Force : FlushDecision::Start;
    }

    const bool due = static_cast<u64>(in.filled) * 2u >= in.capacity || in.interval_elapsed;
    if (!due || (in.yields_to_loader && in.loader_busy))
    {
        return FlushDecision::Wait;
    }
    return FlushDecision::Start;
}

void set_background_writer_paused(bool paused)
{
    s_writer.set_paused(paused);
}

} // namespace detail

// ------------------------------------------------------------------------------------------------
// Appender

bool Appender::start(const AppenderConfig& config)
{
    EMBER_VERIFY_MSG(!m_started, "Appender: started twice");

    if (!m_target.begin())
    {
        return false;
    }

    m_capacity = round_up_half(config.buffer_bytes);
    m_halves = mem::make_unique<u8[]>(config.tag, static_cast<usize>(m_capacity) * 2u, mem::Alignment::Align64);
    m_fill_index = 0;
    m_filled = 0;
    m_reserved = 0;
    m_oldest_ticks = 0;
    m_interval_ticks = time::ms_to_ticks(config.flush_interval_ms);
    m_dropped_untaken = 0;
    m_job = nullptr;
    m_job_bytes = 0;
    m_pending = false;
    m_failed = false;
    m_stats = {};

    if (!s_writer.attach(*this))
    {
        m_halves.reset();
        m_target.end();
        return false;
    }

    m_started = true;
    return true;
}

bool Appender::append(std::span<const u8> bytes)
{
    const u32 size = static_cast<u32>(bytes.size());
    const std::span<u8> room = reserve(size);
    if (room.size() < size || size == 0)
    {
        return size == 0 && m_started;
    }

    std::memcpy(room.data(), bytes.data(), size);
    commit(size);
    return true;
}

std::span<u8> Appender::reserve(u32 bytes)
{
    EMBER_ASSERT_MSG(m_reserved == 0, "Appender: reserve without a commit");

    if (!m_started || bytes > m_capacity)
    {
        drop(bytes);
        return {};
    }

    // No room left in this half: hand it over now, or drop when the other is still in flight.
    if (m_filled + bytes > m_capacity && !start_flush(true))
    {
        drop(bytes);
        return {};
    }

    m_reserved = bytes;
    return std::span<u8>{ m_halves.get() + static_cast<usize>(m_fill_index) * m_capacity + m_filled, bytes };
}

void Appender::commit(u32 bytes)
{
    EMBER_ASSERT_MSG(bytes <= m_reserved, "Appender: committed %u of %u reserved bytes", bytes, m_reserved);
    m_reserved = 0;

    if (bytes == 0)
    {
        return;
    }

    if (m_filled == 0)
    {
        m_oldest_ticks = time::now();
    }
    m_filled += bytes;
    update();
}

void Appender::update()
{
    if (!m_started || m_filled == 0)
    {
        return;
    }

    // The cheap inputs first: the lock and the loaders only when a flush could start.
    detail::FlushInputs in;
    in.filled = m_filled;
    in.capacity = m_capacity;
    in.interval_elapsed = interval_elapsed();
    in.yields_to_loader = m_target.yields_to_loader();
    if (detail::decide_flush(in) == detail::FlushDecision::Wait)
    {
        return;
    }

    in.loader_busy = in.yields_to_loader && fs::loaders_busy();
    const detail::FlushDecision decision = detail::decide_flush(in);
    if (decision != detail::FlushDecision::Wait)
    {
        start_flush(decision == detail::FlushDecision::Force);
    }
}

bool Appender::drain(u32 timeout_ms)
{
    if (!m_started)
    {
        return true;
    }

    // A crash on the writer's own thread: its job will never finish.
    if (current_thread_id() == s_writer.thread_id())
    {
        return false;
    }

    const u64 deadline = deadline_after_ms(timeout_ms);
    for (;;)
    {
        if (!s_writer.wait_idle(*this, deadline))
        {
            return false;
        }

        if (m_filled == 0)
        {
            break;
        }

        if (!s_writer.lock(deadline))
        {
            return false;
        }

        if (m_failed)
        {
            s_writer.unlock();
            return false;
        }

        s_writer.submit_locked(*this, m_halves.get() + static_cast<usize>(m_fill_index) * m_capacity, m_filled, false);
        s_writer.unlock();
        m_fill_index ^= 1u;
        m_filled = 0;
    }

    return !failed();
}

void Appender::stop()
{
    if (!m_started)
    {
        return;
    }

    drain(kStopTimeoutMs);
    s_writer.detach(*this);
    m_target.end();
    m_halves.reset();
    m_filled = 0;
    m_started = false;
}

bool Appender::failed() const
{
    if (!m_started)
    {
        return m_failed;
    }

    s_writer.lock(0);
    const bool failed = m_failed;
    s_writer.unlock();
    return failed;
}

AppenderStats Appender::stats() const
{
    AppenderStats stats;
    if (m_started)
    {
        s_writer.lock(0);
        stats = m_stats;
        s_writer.unlock();
    }
    else
    {
        stats = m_stats;
    }
    return stats;
}

u64 Appender::take_dropped()
{
    const u64 dropped = m_dropped_untaken;
    m_dropped_untaken = 0;
    return dropped;
}

bool Appender::start_flush(bool forced)
{
    s_writer.lock(0);
    if (m_pending || m_failed)
    {
        // A failed appender writes nothing more: what it holds is discarded.
        if (m_failed)
        {
            m_filled = 0;
        }
        s_writer.unlock();
        return false;
    }

    s_writer.submit_locked(*this, m_halves.get() + static_cast<usize>(m_fill_index) * m_capacity, m_filled, forced);
    s_writer.unlock();

    m_fill_index ^= 1u;
    m_filled = 0;
    return true;
}

bool Appender::interval_elapsed() const
{
    return m_filled > 0 && time::now() - m_oldest_ticks >= m_interval_ticks;
}

void Appender::drop(u32 bytes)
{
    m_dropped_untaken += bytes;
    m_stats.bytes_dropped += bytes;
}

// ------------------------------------------------------------------------------------------------
// All appenders

void update_appenders()
{
    for (Appender* appender : s_writer.slots())
    {
        if (appender != nullptr)
        {
            appender->update();
        }
    }
}

bool drain_appenders(u32 timeout_ms)
{
    bool all = true;
    for (Appender* appender : s_writer.slots())
    {
        if (appender != nullptr)
        {
            all = appender->drain(timeout_ms) && all;
        }
    }
    return all;
}

bool background_writer_busy()
{
    return s_writer.busy();
}

ThreadId background_writer_thread()
{
    return s_writer.thread_id();
}

} // namespace ember::sys
