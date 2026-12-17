// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: frame_stats.cpp
// Brief: FrameClock: a ring of the last frames' periods and work times, and their means.
// ================================================================================================

#include "ember/engine/renderer/frame_stats.hpp"

namespace ember::renderer
{

void FrameClock::add(f32 period_ms, f32 work_ms)
{
    m_period_ms[m_next] = period_ms;
    m_work_ms[m_next] = work_ms;
    m_next = (m_next + 1) % kWindow;
    m_count = m_count < kWindow ? m_count + 1 : kWindow;
    ++m_frames;
}

FrameStats FrameClock::stats() const
{
    FrameStats stats;
    stats.frames = m_frames;
    if (m_count == 0)
    {
        return stats;
    }

    f32 period_sum = 0.0f;
    f32 work_sum = 0.0f;
    for (u32 i = 0; i < m_count; ++i)
    {
        period_sum += m_period_ms[i];
        work_sum += m_work_ms[i];
        stats.max_frame_ms = m_period_ms[i] > stats.max_frame_ms ? m_period_ms[i] : stats.max_frame_ms;
    }

    const f32 count = static_cast<f32>(m_count);
    stats.frame_ms = period_sum / count;
    stats.work_ms = work_sum / count;
    stats.fps = stats.frame_ms > 0.0f ? 1000.0f / stats.frame_ms : 0.0f;
    return stats;
}

void FrameClock::reset()
{
    *this = FrameClock{};
}

} // namespace ember::renderer
