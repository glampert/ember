// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: frame_log.hpp
// Brief: The frame log (core.md §7.3, D-54): every frame's profiler markers and counters as binary
//        rows in a .eflg file, written off the main thread by an Appender (engine/sys/appender.hpp)
//        and read on the host by ember-prof (tools.md).
//
//   game::run: --frame-log user/frames.eflg [--frame-log-kib 64]
//   EMBER_PROFILE_COUNTER("triangles", count);   // this frame's value, a row column
//   profile::frame_log().note("level loaded");  // a marked point between frames
//
// - Main does no text formatting: a row is a copy of the frame's markers with each name replaced
//   by an id. A name is written once, the first time its pointer appears.
// - Debug and Profile only (EMBER_ENABLE_PROFILER): in Release FrameLog is an empty stub and
//   EMBER_PROFILE_COUNTER compiles to nothing (its value is not evaluated).
//
// Format .eflg version 1, little-endian, written as it goes (no CRC: ember-prof reports a
// truncated tail, and a file without an End record is a capture that was cut short):
//   header, 32 bytes: magic "EFLG" (make_4cc), version u16, flags u16 (0), platform u8 (Platform),
//                     reserved u8 and u16, cycles per second u32 (time::kCyclesPerSecond), first
//                     frame u32, reserved (12 bytes, zero)
//   records: type u8, reserved u8 (0), payload bytes u16, then the payload:
//     Name  (1): id u16, length u8, the characters (no terminator)
//     Frame (2): index u32, cycles u32, dropped markers u16, marker count u16, counter count u16,
//                flags u16 (kFrame*), then per marker name u16, depth u8, 0 u8, begin u32, end u32
//                (time::cycles() since the frame began), then per counter name u16, 0 u16, value u32
//     Note  (3): frame u32, the text
//     Lost  (4): bytes u64 dropped since the record before (both buffer halves were taken)
//     End   (5): frames u32 logged
// ================================================================================================
#pragma once

#include "ember/engine/bits.hpp"
#include "ember/engine/config.hpp"
#include "ember/engine/profile/frame_profiler.hpp"
#include "ember/engine/types.hpp"

#include <span>
#include <string_view>

#if EMBER_ENABLE_PROFILER
    #include "ember/engine/containers/hash_map.hpp"
    #include "ember/engine/sys/appender.hpp"
    #include "ember/engine/sys/fs/file_target.hpp"
#endif // EMBER_ENABLE_PROFILER

namespace ember::profile
{

namespace eflg
{

constexpr u32 kMagic = make_4cc('E', 'F', 'L', 'G');
constexpr u16 kVersion = 1;
constexpr u32 kHeaderBytes = 32;
constexpr u32 kRecordHeaderBytes = 4;
constexpr u32 kFrameFixedBytes = 16;
constexpr u32 kMarkerBytes = 12;
constexpr u32 kCounterBytes = 8;
constexpr u32 kMaxPayloadBytes = 0xFFFF;
constexpr u32 kMaxNameLength = 255;
constexpr u16 kNoName = 0xFFFF; // the name table was full

enum class RecordType : u8
{
    Name = 1,
    Frame = 2,
    Note = 3,
    Lost = 4,
    End = 5,
};

// Frame flags.
constexpr u16 kFrameWriterBusy = 1u << 0;   // a flush was being written at the frame's end
constexpr u16 kFrameLoaderBusy = 1u << 1;   // an AsyncReader had a request queued
constexpr u16 kFrameFlushStarted = 1u << 2; // this log's appender started a flush since the last row

struct Header
{
    Platform platform = kPlatform;
    u32 cycles_per_second = 0;
    u32 first_frame = 0;
};

struct FrameRecord
{
    u32 index = 0;
    u32 cycles = 0;
    u16 dropped = 0;
    u16 marker_count = 0;
    u16 counter_count = 0;
    u16 flags = 0;
};

struct MarkerRecord
{
    u16 name = kNoName;
    u8 depth = 0;
    u32 begin = 0;
    u32 end = 0;
};

struct CounterRecord
{
    u16 name = kNoName;
    u32 value = 0;
};

// The record header included.
constexpr u32 frame_record_bytes(u32 markers, u32 counters)
{
    return kRecordHeaderBytes + kFrameFixedBytes + markers * kMarkerBytes + counters * kCounterBytes;
}

// Each writes at the start of `out` and returns the bytes written, or 0 when they do not fit (or
// the payload would pass kMaxPayloadBytes). Names are clipped to kMaxNameLength.
u32 write_header(std::span<u8> out, const Header& header);
u32 write_name(std::span<u8> out, u16 id, std::string_view name);
u32 write_note(std::span<u8> out, u32 frame, std::string_view text);
u32 write_lost(std::span<u8> out, u64 bytes);
u32 write_end(std::span<u8> out, u32 frames);

// A Frame record in place: the fixed part, then each marker and counter at the offsets these give
// (out must hold frame_record_bytes(marker_count, counter_count)).
u32 write_frame_start(std::span<u8> out, const FrameRecord& frame);
void write_marker(std::span<u8> out, u32 index, const MarkerRecord& marker);
void write_counter(std::span<u8> out, u32 marker_count, u32 index, const CounterRecord& counter);

} // namespace eflg

struct FrameLogStats
{
    u32 frames = 0;
    u32 names = 0;
    u64 bytes_dropped = 0;
};

#if EMBER_ENABLE_PROFILER

class FrameLog final
{
public:
    static constexpr u32 kMaxNames = 256;
    static constexpr u32 kMaxCounters = 64; // per frame
    static constexpr u32 kDefaultBufferKib = 64;

    FrameLog() = default;
    ~FrameLog() { stop(); }

    FrameLog(const FrameLog&) = delete;
    FrameLog& operator=(const FrameLog&) = delete;

    // An engine path under user/; buffer_kib per half. Writes the header. False: not logging.
    bool start(const char* path, u32 buffer_kib, u32 first_frame);
    bool active() const { return m_active; }

    // After FrameProfiler::end_frame, with its last_frame(): one row.
    void end_frame(const FrameView& frame);

    // A Note record at the current frame.
    void note(const char* text);

    // This frame's value for a counter (a string literal); the last value in a frame wins. More
    // than kMaxCounters in a frame are dropped.
    void counter(const char* name, u32 value);

    // The End record, then everything written and the memory freed.
    void stop();

    FrameLogStats stats() const { return m_stats; }

private:
    struct Counter
    {
        const char* name;
        u32 value;
    };

    u16 name_id(const char* name);
    void write_lost_if_any();

    sys::fs::FileTarget m_target;
    sys::Appender m_appender{ m_target };
    HashMap<const char*, u16> m_names;
    Counter m_counters[kMaxCounters] = {};
    u32 m_counter_count = 0;
    u32 m_next_frame = 0; // the frame a note belongs to
    u32 m_last_flushes = 0;
    FrameLogStats m_stats;
    bool m_active = false;
};

    #define EMBER_PROFILE_COUNTER(name, value) ::ember::profile::frame_log().counter("" name "", (value))

#else // EMBER_ENABLE_PROFILER

class FrameLog final
{
public:
    static constexpr u32 kDefaultBufferKib = 64;

    bool start(const char*, u32, u32) { return false; }
    bool active() const { return false; }
    void end_frame(const FrameView&) {}
    void note(const char*) {}
    void counter(const char*, u32) {}
    void stop() {}
    FrameLogStats stats() const { return {}; }
};

    #define EMBER_PROFILE_COUNTER(name, value) static_cast<void>(sizeof("" name ""))

#endif // EMBER_ENABLE_PROFILER

// The frame log game::run feeds and EMBER_PROFILE_COUNTER records into.
FrameLog& frame_log();

} // namespace ember::profile
