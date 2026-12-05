// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: frame_profiler_tests.cpp
// Brief: FrameProfiler and EMBER_PROFILE_SCOPE: nesting and order, scopes outside a frame, the
//        double buffer, the marker and depth limits, stats and the slowest frame, and the cost of
//        a scope (logged). Release builds check that the stubs record nothing.
//
// Each test owns its profiler on the heap: three frames of markers are too big for a PS2 stack.
// ================================================================================================

#include "ember/engine/profile/frame_profiler.hpp"

#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/test/test.hpp"
#include "ember/engine/time/time.hpp"

#include <cstring>

using namespace ember;

#if EMBER_ENABLE_PROFILER

namespace
{

mem::UniquePtr<profile::FrameProfiler> make_profiler()
{
    return mem::make_unique<profile::FrameProfiler>(mem::Tag::Tests);
}

bool named(const profile::Marker& marker, const char* name)
{
    return std::strcmp(marker.name, name) == 0;
}

bool contains(const profile::Marker& outer, const profile::Marker& inner)
{
    return outer.begin <= inner.begin && inner.end <= outer.end;
}

void spin_us(u32 us)
{
    const u32 start = time::cycles();
    const u32 span = us * (time::kCyclesPerSecond / 1'000'000);

    while (time::cycles() - start < span)
    {
    }
}

void nest(profile::FrameProfiler& profiler, u32 levels)
{
    if (levels > 0)
    {
        const profile::Scope scope{ profiler, "nest" };
        nest(profiler, levels - 1);
    }
}

} // namespace

EMBER_TEST(FrameProfiler, NestedScopes)
{
    const mem::UniquePtr<profile::FrameProfiler> profiler = make_profiler();

    profiler->begin_frame(7);
    {
        const profile::Scope a{ *profiler, "a" };
        {
            const profile::Scope b{ *profiler, "b" };
        }
        {
            const profile::Scope c{ *profiler, "c" };
            const profile::Scope d{ *profiler, "d" };
        }
    }
    {
        const profile::Scope e{ *profiler, "e" };
    }
    profiler->end_frame();

    const profile::FrameView frame = profiler->last_frame();
    EMBER_CHECK_EQ(frame.index, 7u);
    EMBER_CHECK_EQ(frame.dropped, 0u);
    EMBER_REQUIRE(frame.markers.size() == 5);

    // In the order they began, with their depths.
    const char* const kNames[] = { "a", "b", "c", "d", "e" };
    const u8 kDepths[] = { 0, 1, 1, 2, 0 };

    for (u32 i = 0; i < 5; ++i)
    {
        const profile::Marker& marker = frame.markers[i];
        EMBER_CHECK(named(marker, kNames[i]));
        EMBER_CHECK_EQ(marker.depth, kDepths[i]);
        EMBER_CHECK(marker.begin <= marker.end);
        EMBER_CHECK(marker.end <= frame.cycles);
    }

    // Children lie inside their parents; siblings follow each other.
    EMBER_CHECK(contains(frame.markers[0], frame.markers[1]));
    EMBER_CHECK(contains(frame.markers[0], frame.markers[2]));
    EMBER_CHECK(contains(frame.markers[2], frame.markers[3]));
    EMBER_CHECK(frame.markers[1].end <= frame.markers[2].begin);
    EMBER_CHECK(frame.markers[0].end <= frame.markers[4].begin);
}

EMBER_TEST(FrameProfiler, ScopesOutsideAFrameRecordNothing)
{
    const mem::UniquePtr<profile::FrameProfiler> profiler = make_profiler();

    EMBER_CHECK(!profiler->in_frame());
    {
        const profile::Scope before{ *profiler, "before" };
    }

    profiler->begin_frame(0);
    EMBER_CHECK(profiler->in_frame());
    profiler->end_frame();
    EMBER_CHECK(!profiler->in_frame());

    {
        const profile::Scope after{ *profiler, "after" };
    }

    EMBER_CHECK(profiler->last_frame().markers.empty());
    EMBER_CHECK_EQ(profiler->last_frame().dropped, 0u);
}

EMBER_TEST(FrameProfiler, DoubleBuffered)
{
    const mem::UniquePtr<profile::FrameProfiler> profiler = make_profiler();
    EMBER_CHECK(profiler->last_frame().markers.empty()); // nothing complete yet

    profiler->begin_frame(1);
    {
        const profile::Scope first{ *profiler, "first" };
    }
    profiler->end_frame();

    // While frame 2 records, the last frame is still frame 1.
    profiler->begin_frame(2);
    {
        const profile::Scope second{ *profiler, "second" };
        EMBER_CHECK_EQ(profiler->last_frame().index, 1u);
        EMBER_REQUIRE(profiler->last_frame().markers.size() == 1);
        EMBER_CHECK(named(profiler->last_frame().markers[0], "first"));
    }
    profiler->end_frame();

    EMBER_CHECK_EQ(profiler->last_frame().index, 2u);
    EMBER_REQUIRE(profiler->last_frame().markers.size() == 1);
    EMBER_CHECK(named(profiler->last_frame().markers[0], "second"));
}

EMBER_TEST(FrameProfiler, Limits)
{
    const mem::UniquePtr<profile::FrameProfiler> profiler = make_profiler();

    // More markers than a frame holds.
    profiler->begin_frame(0);
    for (u32 i = 0; i < profile::kMaxMarkers + 5; ++i)
    {
        const profile::Scope scope{ *profiler, "many" };
    }
    profiler->end_frame();
    EMBER_CHECK_EQ(profiler->last_frame().markers.size(), usize{ profile::kMaxMarkers });
    EMBER_CHECK_EQ(profiler->last_frame().dropped, 5u);

    // Deeper than the stack: the levels past it are dropped, the rest kept.
    profiler->begin_frame(1);
    nest(*profiler, profile::kMaxDepth + 3);
    profiler->end_frame();

    const profile::FrameView deep = profiler->last_frame();
    EMBER_CHECK_EQ(deep.markers.size(), usize{ profile::kMaxDepth });
    EMBER_CHECK_EQ(deep.dropped, 3u);
    EMBER_CHECK_EQ(deep.markers.back().depth, profile::kMaxDepth - 1);
    EMBER_CHECK(contains(deep.markers.front(), deep.markers.back()));

    // The next frame starts clean.
    profiler->begin_frame(2);
    {
        const profile::Scope one{ *profiler, "one" };
    }
    profiler->end_frame();
    EMBER_CHECK_EQ(profiler->last_frame().markers.size(), usize{ 1 });
    EMBER_CHECK_EQ(profiler->last_frame().dropped, 0u);
}

EMBER_TEST(FrameProfiler, StatsAndSlowestFrame)
{
    const mem::UniquePtr<profile::FrameProfiler> profiler = make_profiler();

    for (u32 index = 0; index < 4; ++index)
    {
        profiler->begin_frame(index);
        {
            const profile::Scope work{ *profiler, index == 2 ? "slow" : "fast" };
            spin_us(index == 2 ? 2000 : 0);
        }
        profiler->end_frame();
    }

    const profile::FrameStats& stats = profiler->stats();
    EMBER_CHECK_EQ(stats.frames, 4u);
    EMBER_CHECK_EQ(stats.max_index, 2u);
    EMBER_CHECK(stats.max_cycles >= 2000 * (time::kCyclesPerSecond / 1'000'000));
    EMBER_CHECK(stats.total_cycles >= stats.max_cycles);

    // The slowest frame is a copy: later frames do not disturb it.
    const profile::FrameView slowest = profiler->slowest_frame();
    EMBER_CHECK_EQ(slowest.index, 2u);
    EMBER_CHECK_EQ(slowest.cycles, stats.max_cycles);
    EMBER_REQUIRE(slowest.markers.size() == 1);
    EMBER_CHECK(named(slowest.markers[0], "slow"));

    profiler->reset_stats();
    EMBER_CHECK_EQ(profiler->stats().frames, 0u);
    EMBER_CHECK(profiler->slowest_frame().markers.empty());
}

EMBER_TEST(FrameProfiler, MacroRecordsIntoTheGlobalProfiler)
{
    profile::FrameProfiler& profiler = profile::frame_profiler();

    profiler.begin_frame(42);
    {
        EMBER_PROFILE_SCOPE("macro");
        EMBER_PROFILE_SCOPE("inner"); // a second scope in the same block: the names are unique
    }
    profiler.end_frame();

    const profile::FrameView frame = profiler.last_frame();
    EMBER_CHECK_EQ(frame.index, 42u);
    EMBER_REQUIRE(frame.markers.size() == 2);
    EMBER_CHECK(named(frame.markers[0], "macro"));
    EMBER_CHECK_EQ(frame.markers[1].depth, 1u);
}

    #if !EMBER_ENABLE_ASSERTS
// A scope left open across end_frame (a Debug assert) ends with the frame, and its late end
// changes nothing.
EMBER_TEST(FrameProfiler, ScopeOpenAtEndFrame)
{
    const mem::UniquePtr<profile::FrameProfiler> profiler = make_profiler();

    profiler->begin_frame(0);
    {
        const profile::Scope open{ *profiler, "open" };
        profiler->end_frame();
    }

    const profile::FrameView frame = profiler->last_frame();
    EMBER_REQUIRE(frame.markers.size() == 1);
    EMBER_CHECK_EQ(frame.markers[0].end, frame.cycles);
}
    #endif // !EMBER_ENABLE_ASSERTS

// Information only: what a scope costs (begin and end), for core.md §7. PCSX2 is not hardware.
EMBER_TEST(FrameProfiler, CostPerScope)
{
    const mem::UniquePtr<profile::FrameProfiler> profiler = make_profiler();
    constexpr u32 kFrames = 20;
    constexpr u32 kScopes = 500;
    u32 cycles = 0;

    for (u32 index = 0; index < kFrames; ++index)
    {
        profiler->begin_frame(index);
        const u32 start = time::cycles();
        for (u32 i = 0; i < kScopes; ++i)
        {
            const profile::Scope scope{ *profiler, "cost" };
        }
        cycles += time::cycles() - start;
        profiler->end_frame();
        EMBER_CHECK_EQ(profiler->last_frame().dropped, 0u);
    }

    const u32 per_scope = cycles / (kFrames * kScopes);
    const u32 per_scope_ns = static_cast<u32>(time::cycles_to_us(cycles) * 1000.0f / (kFrames * kScopes));
    log::info(log::Channel::Test, "FrameProfiler: a scope costs %u counter units, %u ns", per_scope, per_scope_ns);
}

#else // EMBER_ENABLE_PROFILER

EMBER_TEST(FrameProfiler, CompiledOut)
{
    profile::FrameProfiler& profiler = profile::frame_profiler();

    profiler.begin_frame(1);
    {
        EMBER_PROFILE_SCOPE("nothing");
    }
    profiler.end_frame();

    EMBER_CHECK(!profiler.in_frame());
    EMBER_CHECK(profiler.last_frame().markers.empty());
    EMBER_CHECK_EQ(profiler.stats().frames, 0u);
}

#endif // EMBER_ENABLE_PROFILER
