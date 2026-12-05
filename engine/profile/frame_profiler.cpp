// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: frame_profiler.cpp
// Brief: FrameProfiler's frame boundaries (buffer swap, stats, the slowest-frame copy), the exit
//        report and the global profiler, a constinit object in .bss.
// ================================================================================================

#include "ember/engine/profile/frame_profiler.hpp"

#include "ember/engine/log.hpp"

#include <cstring>

namespace ember::profile
{
namespace
{

static constinit FrameProfiler s_frame_profiler;

} // namespace

FrameProfiler& frame_profiler()
{
    return s_frame_profiler;
}

#if EMBER_ENABLE_PROFILER

namespace
{

inline u32 whole_us(u32 cycles)
{
    return static_cast<u32>(time::cycles_to_us(cycles) + 0.5f);
}

} // namespace

void FrameProfiler::begin_frame(u32 index)
{
    EMBER_ASSERT_MSG(!m_in_frame, "begin_frame(%u) while frame %u is open", index, m_frames[m_current].index);
    if (m_in_frame)
    {
        end_frame();
    }

    Frame& frame = m_frames[m_current];
    frame.count = 0;
    frame.index = index;
    frame.cycles = 0;
    frame.dropped = 0;
    m_depth = 0;

    #if EMBER_ENABLE_ASSERTS
    m_thread = sys::current_thread_id();
    #endif // EMBER_ENABLE_ASSERTS

    m_in_frame = true;
    m_start = time::cycles(); // Last, so the setup above is not part of the frame.
}

void FrameProfiler::end_frame()
{
    const u32 length = time::cycles() - m_start;

    EMBER_ASSERT_MSG(m_in_frame, "end_frame without begin_frame");
    if (!m_in_frame)
    {
        return;
    }

    // Scopes nest inside frames. Without asserts, one left open ends with the frame.
    Frame& frame = m_frames[m_current];
    EMBER_ASSERT_MSG(m_depth == 0, "profile scope \"%s\" still open at end_frame",
                     frame.markers[m_open[m_depth - 1]].name);

    while (m_depth > 0)
    {
        frame.markers[m_open[--m_depth]].end = length;
    }

    frame.cycles = length;
    ++m_stats.frames;
    m_stats.total_cycles += length;

    // The slowest frame keeps its own copy, made only when the maximum moves.
    if (m_stats.frames == 1 || length > m_stats.max_cycles)
    {
        m_stats.max_cycles = length;
        m_stats.max_index = frame.index;

        std::memcpy(m_slowest.markers, frame.markers, frame.count * sizeof(Marker));
        m_slowest.count = frame.count;
        m_slowest.index = frame.index;
        m_slowest.cycles = frame.cycles;
        m_slowest.dropped = frame.dropped;
    }

    m_current ^= 1;
    m_in_frame = false;
}

void FrameProfiler::reset_stats()
{
    m_stats = FrameStats{};
    m_slowest.count = 0;
    m_slowest.index = 0;
    m_slowest.cycles = 0;
    m_slowest.dropped = 0;
}

void log_report(const FrameProfiler& profiler)
{
    const FrameStats& stats = profiler.stats();
    if (stats.frames == 0)
    {
        return;
    }

    // One 64-bit division (a libgcc call on the EE), once at exit.
    const u32 mean_us = whole_us(static_cast<u32>(stats.total_cycles / stats.frames));
    const u32 max_us = whole_us(stats.max_cycles);
    log::info(log::Channel::Core, "Frames: %u, mean %u us, max %u us (frame %u)", stats.frames, mean_us, max_us,
              stats.max_index);

    const FrameView slowest = profiler.slowest_frame();
    const u32 count = static_cast<u32>(slowest.markers.size());
    log::info(log::Channel::Core, "Slowest frame %u: %u us, %u markers, %u dropped", slowest.index, max_us, count,
              slowest.dropped);

    for (const Marker& marker : slowest.markers)
    {
        const int indent = 2 + 2 * static_cast<int>(marker.depth);
        const u32 us = whole_us(marker.end - marker.begin);
        log::info(log::Channel::Core, "%*s%s %u us", indent, "", marker.name, us);
    }
}

#endif // EMBER_ENABLE_PROFILER

} // namespace ember::profile
