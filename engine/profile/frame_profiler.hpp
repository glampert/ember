// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: frame_profiler.hpp
// Brief: Per-frame CPU markers: EMBER_PROFILE_SCOPE("name") records when its scope began and
//        ended within the frame; FrameProfiler keeps the last complete frame, the slowest frame
//        and frame-time stats. docs/architecture/core.md §7, D-42.
//
//   profile::frame_profiler().begin_frame(index);   // the game loop does this
//   { EMBER_PROFILE_SCOPE("update"); ... }
//   profile::frame_profiler().end_frame();
//   profile::frame_profiler().last_frame().markers  // in the order they began, with depths
//
// - Names are string literals (the macro accepts nothing else), so they exist in every build.
// - Times are time::cycles() since begin_frame: a frame longer than the counter's wrap (4.29 s on
//   a PC, 14.6 s on the PS2) reads short.
// - More than kMaxMarkers markers in a frame, or nesting deeper than kMaxDepth, are counted as
//   dropped and not recorded. Scopes outside a frame record nothing.
// - Main thread only until M2's threads: a Debug assert checks the thread.
// - With EMBER_ENABLE_PROFILER 0 (Release) the classes are empty stubs and EMBER_PROFILE_SCOPE
//   compiles to nothing.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

#include <span>

#if EMBER_ENABLE_PROFILER
    #include "ember/engine/assert.hpp"
    #include "ember/engine/sys/thread.hpp"
    #include "ember/engine/time/time.hpp"
#endif // EMBER_ENABLE_PROFILER

namespace ember::profile
{

constexpr u32 kMaxMarkers = 512; // per frame
constexpr u32 kMaxDepth = 32;
constexpr u32 kNoMarker = 0xFFFFFFFFu;

struct Marker
{
    const char* name; // a string literal
    u32 begin;        // time::cycles() since the frame began
    u32 end;
    u8 depth; // 0: opened directly in the frame
};

struct FrameView
{
    u32 index = 0;   // as given to begin_frame
    u32 cycles = 0;  // begin_frame to end_frame
    u32 dropped = 0; // markers that did not fit
    std::span<const Marker> markers;
};

struct FrameStats
{
    u32 frames = 0;
    u64 total_cycles = 0;
    u32 max_cycles = 0;
    u32 max_index = 0; // the slowest frame's index
};

#if EMBER_ENABLE_PROFILER

class FrameProfiler final
{
public:
    constexpr FrameProfiler() = default;
    FrameProfiler(const FrameProfiler&) = delete;
    FrameProfiler& operator=(const FrameProfiler&) = delete;

    void begin_frame(u32 index);
    void end_frame();

    bool in_frame() const { return m_in_frame; }

    // The previous complete frame: stays valid while the next one records.
    FrameView last_frame() const { return view(m_frames[m_current ^ 1]); }

    // A copy of the longest frame since reset_stats().
    FrameView slowest_frame() const { return view(m_slowest); }

    const FrameStats& stats() const { return m_stats; }

    // Re-arm at the phase to measure (after loading, say).
    void reset_stats();

    // For Scope: returns kNoMarker when nothing was recorded.
    u32 begin_marker(const char* name);
    void end_marker(u32 marker);

private:
    struct Frame
    {
        Marker markers[kMaxMarkers];
        u32 count;
        u32 index;
        u32 cycles;
        u32 dropped;
    };

    static FrameView view(const Frame& frame)
    {
        return FrameView{ frame.index, frame.cycles, frame.dropped,
                          std::span<const Marker>{ frame.markers, frame.count } };
    }

    Frame m_frames[2]{};
    Frame m_slowest{};
    u32 m_open[kMaxDepth]{}; // indices of the open markers, outermost first
    u32 m_depth = 0;
    u32 m_current = 0; // the frame being recorded; the other is the last complete one
    u32 m_start = 0;   // time::cycles() at begin_frame
    FrameStats m_stats{};
    bool m_in_frame = false;

    #if EMBER_ENABLE_ASSERTS
    sys::ThreadId m_thread = 0;
    #endif // EMBER_ENABLE_ASSERTS
};

inline u32 FrameProfiler::begin_marker(const char* name)
{
    if (!m_in_frame)
    {
        return kNoMarker;
    }

    #if EMBER_ENABLE_ASSERTS
    EMBER_ASSERT_MSG(sys::current_thread_id() == m_thread, "profile scope \"%s\" off the frame's thread", name);
    #endif // EMBER_ENABLE_ASSERTS

    Frame& frame = m_frames[m_current];

    // A full frame or stack records nothing more, the children of a dropped scope included.
    if (m_depth == kMaxDepth || frame.count == kMaxMarkers) [[unlikely]]
    {
        ++frame.dropped;
        return kNoMarker;
    }

    const u32 marker = frame.count++;
    frame.markers[marker] = Marker{ name, time::cycles() - m_start, 0, static_cast<u8>(m_depth) };
    m_open[m_depth++] = marker;
    return marker;
}

inline void FrameProfiler::end_marker(u32 marker)
{
    const u32 now = time::cycles() - m_start;

    // Only the innermost open marker can end (scopes nest). A scope left open across end_frame
    // was closed there, so its late end changes nothing.
    if (marker == kNoMarker || m_depth == 0 || m_open[m_depth - 1] != marker)
    {
        return;
    }

    m_frames[m_current].markers[marker].end = now;
    --m_depth;
}

class Scope final
{
public:
    Scope(FrameProfiler& profiler, const char* name)
        : m_profiler{ profiler }
        , m_marker{ profiler.begin_marker(name) }
    {
    }

    ~Scope() { m_profiler.end_marker(m_marker); }

    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    FrameProfiler& m_profiler;
    u32 m_marker;
};

// The frame's stats and the slowest frame's markers, in whole microseconds, on the Core channel.
void log_report(const FrameProfiler& profiler);

    // `"" name ""` admits only a string literal: the marker keeps the pointer.
    #define EMBER_PROFILE_SCOPE(name)                                                                              \
        const ::ember::profile::Scope EMBER_UNIQUE_NAME(ember_profile_scope_){ ::ember::profile::frame_profiler(), \
                                                                               "" name "" }

#else // EMBER_ENABLE_PROFILER

class FrameProfiler final
{
public:
    constexpr FrameProfiler() = default;
    FrameProfiler(const FrameProfiler&) = delete;
    FrameProfiler& operator=(const FrameProfiler&) = delete;

    void begin_frame(u32) {}
    void end_frame() {}
    bool in_frame() const { return false; }
    FrameView last_frame() const { return {}; }
    FrameView slowest_frame() const { return {}; }
    const FrameStats& stats() const { return m_stats; }
    void reset_stats() {}
    u32 begin_marker(const char*) { return kNoMarker; }
    void end_marker(u32) {}

private:
    FrameStats m_stats{};
};

class Scope final
{
public:
    Scope(FrameProfiler&, const char*) {}
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};

inline void log_report(const FrameProfiler&) {}

// Still only a string literal compiles, so Release cannot break what Profile builds.
    #define EMBER_PROFILE_SCOPE(name) static_cast<void>(sizeof("" name ""))

#endif // EMBER_ENABLE_PROFILER

// The profiler EMBER_PROFILE_SCOPE records into.
FrameProfiler& frame_profiler();

} // namespace ember::profile
