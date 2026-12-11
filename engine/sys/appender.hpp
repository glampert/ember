// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: appender.hpp
// Brief: Buffered output written by a background thread (system.md §1.2, D-54): main copies bytes
//        into one half of a double buffer, and the BackgroundWriter hands the other half to an
//        AppendTarget (a file today, a network link later).
//
//   fs::FileTarget target;  target.set_path("user/frames.eflg");
//   sys::Appender out{ target };
//   out.start(sys::AppenderConfig{ 64 * 1024, mem::Tag::Debug });
//   out.append(bytes);            // a copy: main never waits for the device
//   sys::update_appenders();      // once a frame (game::run): the interval policy
//   out.stop();                   // everything written, the halves freed
//
// - Main thread only, except a fatal report, which may append and drain from the crashing thread.
// - A flush starts when a half is half full, or holds data older than the interval, and no
//   fs::AsyncReader has a request queued (for targets that yield to the loader). At 7/8 full it
//   starts anyway. When both halves are taken the bytes are dropped and counted, never waited for.
// - Nothing is allocated before start(): no halves, no thread.
// ================================================================================================
#pragma once

#include "ember/engine/mem/mem.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::sys
{

class BackgroundWriter;

// Where an Appender's bytes go.
class AppendTarget
{
public:
    virtual ~AppendTarget() = default;

    // Main, in Appender::start: create or truncate the file, connect. False: the appender does not
    // start.
    virtual bool begin() = 0;

    // The BackgroundWriter's thread: one flush, the bytes in order. It may not log or allocate.
    // False turns the appender off.
    virtual bool write(std::span<const u8> bytes) = 0;

    // Main, in Appender::stop, after the last write.
    virtual void end() {}

    // True: flushes wait while an fs::AsyncReader has a request queued, since both go through the
    // IOP's file server (one request at a time) and fileXio's one client lock.
    virtual bool yields_to_loader() const { return true; }
};

struct AppenderConfig
{
    u32 buffer_bytes = 64 * 1024; // per half; rounded up to 64 bytes
    mem::Tag tag = mem::Tag::Debug;
    u32 flush_interval_ms = 1000; // data older than this is flushed when the loader is idle
};

struct AppenderStats
{
    u32 flushes = 0;
    u32 forced_flushes = 0; // started at 7/8 full while the loader was busy, or by a full half
    u64 bytes_written = 0;
    u64 bytes_dropped = 0;
    u32 slowest_flush_us = 0; // the target's write, measured on the writer's thread
};

namespace detail
{

struct FlushInputs
{
    u32 filled = 0;   // bytes in the half main is filling
    u32 capacity = 0; // bytes in a half
    bool interval_elapsed = false;
    bool in_flight = false; // the other half is still being written
    bool loader_busy = false;
    bool yields_to_loader = true;
};

enum class FlushDecision : u8
{
    Wait,
    Start,
    Force, // started although the loader is busy
};

// The flush policy, pure so the tests can walk its table.
FlushDecision decide_flush(const FlushInputs& in);

// Tests: a paused writer takes no job, so flushes stay in flight.
void set_background_writer_paused(bool paused);

} // namespace detail

// Pinned: the BackgroundWriter refers to it. The destructor stops it.
class Appender final
{
public:
    explicit Appender(AppendTarget& target)
        : m_target{ target }
    {
    }

    ~Appender() { stop(); }

    Appender(const Appender&) = delete;
    Appender& operator=(const Appender&) = delete;

    // target.begin(), the two halves, a slot with the BackgroundWriter (started by the first
    // appender). False when any of them fails; nothing is left allocated.
    bool start(const AppenderConfig& config);
    bool started() const { return m_started; }

    // Copies the bytes. False when they were dropped: both halves taken, more than a half, the
    // appender failed or not started.
    bool append(std::span<const u8> bytes);

    // In-place encoding: up to `bytes` of room in the filling half, or an empty span (counted as
    // dropped by commit(0)). commit(n) takes the first n bytes; nothing else may run in between.
    std::span<u8> reserve(u32 bytes);
    void commit(u32 bytes);

    // Once a frame: starts a flush the interval made due. update_appenders() calls it for all.
    void update();

    // Writes everything appended so far, waiting up to timeout_ms. False on a timeout, on the
    // writer's own thread (a crash there), or when a write failed.
    bool drain(u32 timeout_ms);

    // drain() with a generous timeout, then end(), the halves freed and the slot released. The
    // last appender to stop joins the thread.
    void stop();

    bool failed() const;
    AppenderStats stats() const;

    // Bytes dropped since the last call: the owner writes a note ahead of its next bytes.
    u64 take_dropped();

private:
    friend class BackgroundWriter;

    bool start_flush(bool forced);
    bool interval_elapsed() const;
    void drop(u32 bytes);

    AppendTarget& m_target;
    mem::UniquePtr<u8[]> m_halves; // two halves, back to back
    u32 m_capacity = 0;            // bytes per half
    u32 m_fill_index = 0;          // the half main fills
    u32 m_filled = 0;
    u32 m_reserved = 0;
    u64 m_oldest_ticks = 0; // time::now() when the filling half got its first byte
    u64 m_interval_ticks = 0;
    u64 m_dropped_untaken = 0;
    bool m_started = false;

    // Shared with the writer, under its lock.
    const u8* m_job = nullptr; // the half in flight
    u32 m_job_bytes = 0;
    bool m_pending = false; // a job queued or being written
    bool m_failed = false;
    AppenderStats m_stats;
};

// Calls update() on every started appender: game::run, once a frame.
void update_appenders();

// Drains every started appender (the fatal path: crash reports reach the file). False when any
// timed out or failed.
bool drain_appenders(u32 timeout_ms);

// A flush is being written. The keyboard's poll backs off on it as on the loader (system.md §5).
bool background_writer_busy();

// 0 when the thread is not running.
ThreadId background_writer_thread();

} // namespace ember::sys
