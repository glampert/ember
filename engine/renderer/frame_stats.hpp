// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: frame_stats.hpp
// Brief: FrameStats, the frame rate and times Renderer::stats() reports in every build, and
//        FrameClock, the window of recent frames they are the means of.
//
// Renderer::end_frame times each frame from the previous present: its period to this present
// (what the display shows), and its work to the call to end_frame (the CPU's update and render,
// without the wait for vsync or the GPU). The profiler is not involved, so Release has them too.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::renderer
{

struct FrameStats
{
    f32 fps = 0.0f;          // frames a second, over the window
    f32 frame_ms = 0.0f;     // the mean period between presents
    f32 work_ms = 0.0f;      // the mean time from a present to the next end_frame call
    f32 max_frame_ms = 0.0f; // the longest period in the window
    u32 frames = 0;          // frames timed since the renderer started
};

class FrameClock final
{
public:
    static constexpr u32 kWindow = 30;

    // One frame's period and work, in milliseconds.
    void add(f32 period_ms, f32 work_ms);

    // The means and the maximum over the last kWindow frames (fewer at the start; zeros before
    // any).
    FrameStats stats() const;

    void reset();

private:
    f32 m_period_ms[kWindow] = {};
    f32 m_work_ms[kWindow] = {};
    u32 m_next = 0;
    u32 m_count = 0;
    u32 m_frames = 0;
};

} // namespace ember::renderer
