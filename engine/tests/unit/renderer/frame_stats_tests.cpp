// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: frame_stats_tests.cpp
// Brief: renderer::FrameClock: the means and maximum over its window of frames.
// ================================================================================================

#include "ember/engine/renderer/frame_stats.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;
using namespace ember::renderer;

EMBER_TEST(FrameClock, EmptyBeforeAnyFrame)
{
    const FrameClock clock;
    const FrameStats stats = clock.stats();
    EMBER_CHECK_EQ(stats.frames, 0u);
    EMBER_CHECK_EQ(stats.fps, 0.0f);
    EMBER_CHECK_EQ(stats.frame_ms, 0.0f);
    EMBER_CHECK_EQ(stats.max_frame_ms, 0.0f);
}

EMBER_TEST(FrameClock, MeansOverTheFramesSoFar)
{
    FrameClock clock;
    clock.add(10.0f, 2.0f);
    clock.add(20.0f, 4.0f);

    const FrameStats stats = clock.stats();
    EMBER_CHECK_EQ(stats.frames, 2u);
    EMBER_CHECK_NEAR(stats.frame_ms, 15.0f, 0.001f);
    EMBER_CHECK_NEAR(stats.work_ms, 3.0f, 0.001f);
    EMBER_CHECK_NEAR(stats.max_frame_ms, 20.0f, 0.001f);
    EMBER_CHECK_NEAR(stats.fps, 1000.0f / 15.0f, 0.01f);
}

EMBER_TEST(FrameClock, KeepsOnlyTheLastWindow)
{
    FrameClock clock;

    // A slow frame, then a whole window at 60 Hz: the slow one leaves the means and the maximum.
    clock.add(100.0f, 90.0f);
    for (u32 i = 0; i < FrameClock::kWindow; ++i)
    {
        clock.add(16.0f, 4.0f);
    }

    FrameStats stats = clock.stats();
    EMBER_CHECK_EQ(stats.frames, FrameClock::kWindow + 1);
    EMBER_CHECK_NEAR(stats.frame_ms, 16.0f, 0.001f);
    EMBER_CHECK_NEAR(stats.work_ms, 4.0f, 0.001f);
    EMBER_CHECK_NEAR(stats.max_frame_ms, 16.0f, 0.001f);
    EMBER_CHECK_NEAR(stats.fps, 62.5f, 0.01f);

    // One more slow frame shows in the maximum and moves the mean by its share of the window.
    clock.add(46.0f, 4.0f);
    stats = clock.stats();
    EMBER_CHECK_NEAR(stats.max_frame_ms, 46.0f, 0.001f);
    EMBER_CHECK_NEAR(stats.frame_ms, 17.0f, 0.001f);

    clock.reset();
    EMBER_CHECK_EQ(clock.stats().frames, 0u);
}
