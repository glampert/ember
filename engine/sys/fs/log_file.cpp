// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: log_file.cpp
// Brief: The log file (engine/sys/fs.hpp, core.md §2): a log sink that buffers until fs::init
//        mounts user/, then hands its lines to an Appender (engine/sys/appender.hpp), whose
//        BackgroundWriter appends them to the file off the main thread.
//
// States:
//   Buffering  registered, user/ not mounted yet: lines go to a 16 KiB boot buffer.
//   Async      from fs::init: the boot lines, then every line, are copied into the appender.
//   Direct     after fs::shutdown stopped the appender (or it could not start): one open, append
//              and close per line on the calling thread, so the run's last lines ("Goodbye") still
//              reach the file once the appender's memory is back (game::run's ledger check).
//   Off        a write failed, or there is no user/ to write to.
//
// Builds without logging (EMBER_ENABLE_LOG 0, Release) compile all of it out: --log-file then
// creates no file.
//
// Derived from doom3-bfg-ps2: src/ps2/debug/log_mirror.cpp (a boot buffer until the root is known,
// one open/append/close per flush, off at the first failure). Only close puts data on a FAT drive
// (iop.md), so the file never stays open between flushes.
// ================================================================================================

#include "ember/engine/sys/fs.hpp"

#include "ember/engine/log.hpp"
#include "ember/engine/sys/appender.hpp"
#include "ember/engine/sys/fs/file_target.hpp"
#include "ember/engine/sys/fs/native.hpp"

#include <cstdio>
#include <cstring>

namespace ember::sys::fs
{

#if EMBER_ENABLE_LOG

namespace
{

constexpr u32 kBootBufferBytes = 16 * 1024;
constexpr u32 kAppenderHalfBytes = 32 * 1024;
constexpr u32 kFatalDrainMs = 2000;
constexpr u32 kDetachDrainMs = 10'000;
constexpr const char* kDefaultFileName = "ember.log";

enum class LogState : u8
{
    Inactive,
    Buffering,
    Async,
    Direct,
    Off,
};

class LogFileSink final : public log::Sink
{
public:
    void write(log::Level level, log::Channel channel, const char* line) override;
    void flush() override;
};

static LogFileSink s_sink;
static LogState s_state = LogState::Inactive;
static FixedString<64> s_path; // "user/<name>"
static FileTarget s_target;    // its device path, kept from attach_log_file() to end_log_file()
static Appender s_appender{ s_target };
static char s_buffer[kBootBufferBytes];
static u32 s_buffered = 0;
static u32 s_dropped = 0;

// The sink is off before this logs anything, so a failure's own line does not come back here.
void turn_off(const char* what)
{
    if (s_state == LogState::Async)
    {
        s_appender.stop();
    }
    s_state = LogState::Off;
    log::warning(log::Channel::Fs, "Log file %s: %s failed; file logging is off", s_path.c_str(), what);
}

// One line and its newline in one write: an append on this thread (Direct), or a copy (Async).
bool emit_line(const char* line, usize length)
{
    const usize clipped = length < log::kMaxLineLength ? length : log::kMaxLineLength;
    const u32 bytes = static_cast<u32>(clipped + 1);

    if (s_state == LogState::Direct)
    {
        char text[log::kMaxLineLength + 1];
        std::memcpy(text, line, clipped);
        text[clipped] = '\n';
        return s_target.write_now(std::span<const u8>{ reinterpret_cast<const u8*>(text), bytes });
    }

    // Lines dropped while both halves were taken: a note ahead of the next line that fits.
    if (const u64 dropped = s_appender.take_dropped(); dropped > 0)
    {
        char note[128];
        const int n = std::snprintf(note, sizeof(note),
                                    "[EMBER] warning fs: Log file: %llu bytes dropped (the writer was busy)\n",
                                    static_cast<unsigned long long>(dropped));
        if (n > 0 && static_cast<usize>(n) < sizeof(note))
        {
            s_appender.append(std::span<const u8>{ reinterpret_cast<const u8*>(note), static_cast<usize>(n) });
        }
    }

    // Straight into the filling half: an empty span means both halves were taken (counted).
    const std::span<u8> room = s_appender.reserve(bytes);
    if (!room.empty())
    {
        std::memcpy(room.data(), line, clipped);
        room[clipped] = '\n';
        s_appender.commit(bytes);
    }
    return true;
}

void LogFileSink::write(log::Level, log::Channel, const char* line)
{
    const usize length = std::strlen(line);

    switch (s_state)
    {
    case LogState::Buffering:
        if (s_buffered + length + 1 > kBootBufferBytes)
        {
            ++s_dropped;
            return;
        }
        std::memcpy(s_buffer + s_buffered, line, length);
        s_buffered += static_cast<u32>(length);
        s_buffer[s_buffered++] = '\n';
        return;

    case LogState::Async:
        if (s_appender.failed())
        {
            turn_off("a write");
            return;
        }
        emit_line(line, length);
        return;

    case LogState::Direct:
        if (!emit_line(line, length))
        {
            turn_off("a write");
        }
        return;

    case LogState::Inactive:
    case LogState::Off: return;
    }
}

// write_always (fatal errors, crash reports): everything buffered reaches its file now, the frame
// log's rows included, within a bound in case the writer cannot finish.
void LogFileSink::flush()
{
    if (s_state == LogState::Async)
    {
        drain_appenders(kFatalDrainMs);
    }
}

} // namespace

EMBER_COLD_FN void begin_log_file(const char* file_name)
{
    if (s_state != LogState::Inactive)
    {
        return;
    }

    const char* name = file_name != nullptr ? file_name : kDefaultFileName;
    s_path.assign("user/");
    if (!s_path.append(name) || !is_valid_path(s_path.c_str()))
    {
        log::error(log::Channel::Fs, "Log file name \"%s\" is not a valid path under user/; file logging is off", name);
        return;
    }

    if (!log::add_sink(&s_sink))
    {
        log::error(log::Channel::Fs, "Log file: no free log sink; file logging is off");
        return;
    }

    s_buffered = 0;
    s_dropped = 0;
    s_state = LogState::Buffering;
}

EMBER_COLD_FN void end_log_file()
{
    if (s_state == LogState::Inactive)
    {
        return;
    }

    log::remove_sink(&s_sink);
    if (s_state == LogState::Async)
    {
        s_appender.stop();
    }
    s_state = LogState::Inactive;
    s_buffered = 0;
}

bool log_file_active()
{
    return s_state == LogState::Buffering || s_state == LogState::Async || s_state == LogState::Direct;
}

namespace detail
{

EMBER_COLD_FN void attach_log_file()
{
    if (s_state != LogState::Buffering)
    {
        return;
    }

    if (!s_target.set_path(s_path.c_str()))
    {
        turn_off("resolving the path");
        return;
    }

    // A new file holding the boot lines, then every later line through the appender. Without one
    // (no thread, no free slot) the lines go straight to the file, as Direct does.
    AppenderConfig config;
    config.buffer_bytes = kAppenderHalfBytes;
    config.tag = mem::Tag::Debug;
    if (s_appender.start(config))
    {
        s_state = LogState::Async;
        s_appender.append(std::span<const u8>{ reinterpret_cast<const u8*>(s_buffer), s_buffered });
    }
    else
    {
        if (!s_target.begin())
        {
            turn_off("opening");
            return;
        }
        s_state = LogState::Direct;
        if (!s_target.write_now(std::span<const u8>{ reinterpret_cast<const u8*>(s_buffer), s_buffered }))
        {
            turn_off("writing the boot lines");
            return;
        }
    }

    s_buffered = 0;

    if (s_dropped > 0)
    {
        log::warning(log::Channel::Fs, "Log file: %u lines did not fit the %u KiB boot buffer", s_dropped,
                     kBootBufferBytes / 1024);
    }
}

EMBER_COLD_FN void detach_log_file()
{
    if (s_state != LogState::Async)
    {
        return;
    }

    const bool drained = s_appender.drain(kDetachDrainMs);
    const AppenderStats stats = s_appender.stats();
    s_appender.stop();
    s_state = drained ? LogState::Direct : LogState::Off;

    log::info(log::Channel::Fs, "Log file: %u flushes (%u forced), %llu bytes written, %llu dropped, slowest %u us",
              stats.flushes, stats.forced_flushes, static_cast<unsigned long long>(stats.bytes_written),
              static_cast<unsigned long long>(stats.bytes_dropped), stats.slowest_flush_us);
}

EMBER_COLD_FN void log_file_unavailable(const char* reason)
{
    if (s_state != LogState::Buffering)
    {
        return;
    }

    s_state = LogState::Off;
    s_buffered = 0;
    log::warning(log::Channel::Fs, "Log file %s: %s; logging to stdout only", s_path.c_str(), reason);
}

} // namespace detail

#else // !EMBER_ENABLE_LOG

// Logging is compiled out: no sink, no buffer, and no file, not even an empty one.
void begin_log_file(const char*) {}
void end_log_file() {}

bool log_file_active()
{
    return false;
}

namespace detail
{

void attach_log_file() {}
void detach_log_file() {}
void log_file_unavailable(const char*) {}

} // namespace detail

#endif // EMBER_ENABLE_LOG

} // namespace ember::sys::fs
