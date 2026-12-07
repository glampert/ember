// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: log_file.cpp
// Brief: The log file (engine/sys/fs.hpp, core.md): a log sink that buffers until fs::init mounts
//        user/, then opens, appends and closes the file for every line.
//
// Derived from doom3-bfg-ps2: src/ps2/debug/log_mirror.cpp (a boot buffer until the root is known,
// one open/append/close per flush, off at the first failure). Only close puts data on a FAT drive
// (iop.md), so the file never stays open between lines.
// ================================================================================================

#include "ember/engine/sys/fs.hpp"

#include "ember/engine/log.hpp"
#include "ember/engine/sys/fs/native.hpp"

#include <cstring>

namespace ember::sys::fs
{
namespace
{

constexpr u32 kBootBufferBytes = 16 * 1024;
constexpr const char* kDefaultFileName = "ember.log";

enum class LogState : u8
{
    Inactive,
    Buffering, // registered; user/ not mounted yet
    Live,      // every line goes to the file
    Off,       // a write failed, or there is no user/ to write to
};

class LogFileSink final : public log::Sink
{
public:
    void write(log::Level level, log::Channel channel, const char* line) override;
};

static LogFileSink s_sink;
static LogState s_state = LogState::Inactive;
static FixedString<64> s_path;  // "user/<name>"
static ResolvedPath s_resolved; // its device path, kept from attach_log_file() to end_log_file()
static char s_buffer[kBootBufferBytes];
static u32 s_buffered = 0;
static u32 s_dropped = 0;

// One line and its newline, appended and closed. The sink is off before this logs anything, so a
// failure's own log line does not come back here.
bool append_line(const char* line, usize length)
{
    WriteFile file;
    if (!file.open(s_resolved, WriteMode::Append))
    {
        return false;
    }

    const bool wrote = file.write(line, static_cast<u32>(length)) == length && file.write("\n", 1) == 1;
    return file.close() && wrote;
}

void turn_off(const char* what)
{
    s_state = LogState::Off;
    log::warning(log::Channel::Fs, "Log file %s: %s failed; file logging is off", s_path.c_str(), what);
}

void LogFileSink::write(log::Level, log::Channel, const char* line)
{
    const usize length = std::strlen(line);

    if (s_state == LogState::Buffering)
    {
        if (s_buffered + length + 1 > kBootBufferBytes)
        {
            ++s_dropped;
            return;
        }

        std::memcpy(s_buffer + s_buffered, line, length);
        s_buffered += static_cast<u32>(length);
        s_buffer[s_buffered++] = '\n';
        return;
    }

    if (s_state == LogState::Live && !append_line(line, length))
    {
        turn_off("a write");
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
    s_state = LogState::Inactive;
    s_buffered = 0;
}

bool log_file_active()
{
    return s_state == LogState::Buffering || s_state == LogState::Live;
}

namespace detail
{

EMBER_COLD_FN void attach_log_file()
{
    if (s_state != LogState::Buffering)
    {
        return;
    }

    // A new file holding the boot lines, then one append per line. The device path is kept, so
    // the last lines still reach the file after fs::shutdown.
    WriteFile file;
    if (!resolve(s_path.c_str(), s_resolved) || !file.open(s_resolved, WriteMode::Truncate))
    {
        turn_off("opening");
        return;
    }

    const bool wrote = file.write(s_buffer, s_buffered) == s_buffered;
    if (!file.close() || !wrote)
    {
        turn_off("writing the boot lines");
        return;
    }

    s_buffered = 0;
    s_state = LogState::Live;

    if (s_dropped > 0)
    {
        log::warning(log::Channel::Fs, "Log file: %u lines did not fit the %u KiB boot buffer", s_dropped,
                     kBootBufferBytes / 1024);
    }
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
} // namespace ember::sys::fs
