// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: memory_card.cpp
// Brief: The memory card device (engine/sys/fs/memory_card.hpp, memory_card.hpp here): libmc over
//        the boot ROM's MCMAN/MCSERV, both slots.
//
// Derived from quake2-ps2: src/ps2/save/memcard.cpp (Refresh, Open, Read, Write, Delete). What the
// card needs (iop.md, ps2-platform.md, libmc.h):
//   - mcInit binds MCSERV's RPC in a loop and never returns without it: MCSERV is started and
//     found resident first. The ROM's PADMAN implies the ROM's MCMAN/MCSERV (ps2sdk's need its own
//     SIO2MAN).
//   - libmc keeps one command in flight with no lock of its own, and a call made while one is
//     pending returns that command's number (positive) instead of an error: one mutex covers each
//     command from the call to its result.
//   - mcSync(0) spins without yielding, which keeps every lower-priority thread (the loader's
//     reads) off the CPU: mcSync(1) is polled with 1 ms sleeps, with a deadline (quake2 waited
//     forever). A command that misses it leaves libmc busy; later calls fail until it completes.
//   - mcOpen takes IOP flags (read 1, write 2, create 0x200), not newlib's; MCMAN has no O_TRUNC
//     (delete, then create), three handles, and no rename with the ROM's MCSERV.
//   - The IOP DMAs results and file data into EE memory: the bounce buffer and the directory table
//     are 64-byte aligned static storage, alive whether or not a command times out. mcGetInfo's
//     outputs are written when the command completes, so they are static too.
//   - Paths are absolute ("/DIR/file"); mcChdir writes through a null pointer when told not to
//     report the old directory.
//   - PCSX2 counts a card busy for 300 vsyncs after it was last written or erased, and asks before
//     shutting down meanwhile: commands that may write stamp the time, and settle_memory_cards()
//     waits it out at exit.
// ================================================================================================

#include "ember/engine/ps2/sys/fs/memory_card.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/ps2/sys/iop/module_manager.hpp"
#include "ember/engine/sys/fs/memory_card_tracker.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/time/time.hpp"

#include <cstring>
#include <libmc.h>

namespace ember::sys::fs
{
namespace
{

constexpr const char* kMcServer = "mcserv"; // MCSERV's IRX name

constexpr u32 kInfoMs = 2'000;
constexpr u32 kCommandMs = 5'000;
constexpr u32 kFormatMs = 60'000;
constexpr u32 kPollUs = 1'000;

constexpr u32 kBounceBytes = 16 * 1024;
constexpr u32 kMaxOpenFiles = 3;

constexpr int kOpenRead = 0x0001;
constexpr int kOpenWrite = 0x0002;
constexpr int kOpenCreate = 0x0200;
constexpr int kSeekSet = 0;
constexpr int kSeekEnd = 2;
constexpr int kNoSlot = 0; // libmc's multitap position

constexpr s32 kResultNoEntry = -4;

alignas(64) static u8 s_bounce[kBounceBytes];
alignas(64) static sceMcTblGetDir s_entry[1];
static int s_info_type = 0;
static int s_info_free = 0;
static int s_info_format = 0;

static detail::MemoryCardTracker s_trackers[kMemoryCardPorts];
static Mutex s_lock;
static bool s_started = false;
static bool s_wedged = false; // a command outlived its deadline and may still be in flight
static u32 s_open_files = 0;
static s32 s_writing[kMaxOpenFiles] = { -1, -1, -1 }; // descriptors open for writing
static u64 s_last_write = 0;                          // time::now() after the last command that may write; 0: none yet

int libmc_port(MemoryCardPort port)
{
    return static_cast<int>(memory_card_index(port));
}

// libmc has no command in flight. After a missed deadline, true once that command has finished.
bool card_idle()
{
    if (!s_wedged)
    {
        return true;
    }

    int command = 0;
    int result = 0;
    if (mcSync(MC_NOWAIT, &command, &result) != 0) // 1: it finished; -1: nothing registered
    {
        s_wedged = false;
    }
    return !s_wedged;
}

// The result of the command just issued. `issued` is the libmc call's own return: 0 when queued.
// False when it was not queued or did not finish in time.
bool finish(int issued, u32 deadline_ms, s32& result)
{
    if (issued != 0)
    {
        result = issued < 0 ? issued : -1;
        return false;
    }

    const u64 deadline = time::now() + time::ms_to_ticks(deadline_ms);
    for (;;)
    {
        int command = 0;
        int answer = 0;
        const int state = mcSync(MC_NOWAIT, &command, &answer);
        if (state == 1)
        {
            result = answer;
            return true;
        }
        if (state < 0)
        {
            result = -1;
            return false;
        }
        if (time::now() >= deadline)
        {
            s_wedged = true;
            result = -1;
            return false;
        }

        sleep_us(kPollUs);
    }
}

// Lock held.
MemoryCardInfo probe_locked(MemoryCardPort port)
{
    detail::MemoryCardTracker& tracker = s_trackers[memory_card_index(port)];
    if (!s_started)
    {
        detail::card_tracker_no_driver(tracker);
        return detail::card_tracker_info(tracker, port);
    }

    if (!card_idle())
    {
        detail::card_tracker_unsettled(tracker);
        return detail::card_tracker_info(tracker, port);
    }

    for (u32 attempt = 0; attempt < detail::kMemoryCardProbeAttempts; ++attempt)
    {
        s32 result = 0;
        const int issued = mcGetInfo(libmc_port(port), kNoSlot, &s_info_type, &s_info_free, &s_info_format);
        if (!finish(issued, kInfoMs, result))
        {
            detail::card_tracker_unsettled(tracker);
            tracker.last_result = result;
            return detail::card_tracker_info(tracker, port);
        }

        if (detail::card_tracker_apply(tracker, result, s_info_type, s_info_free) == detail::MemoryCardProbeStep::Done)
        {
            return detail::card_tracker_info(tracker, port);
        }
    }

    detail::card_tracker_unsettled(tracker);
    return detail::card_tracker_info(tracker, port);
}

// Lock held. One command with a path, its result through `result`.
bool path_command(int issued, s32& result)
{
    return finish(issued, kCommandMs, result);
}

// Lock held. After a command that may have written the card (data, a close that commits it, a
// delete, a new folder, a format): whatever its result, the card saw writes.
void stamp_write()
{
    s_last_write = time::now();
}

bool get_entry(MemoryCardPort port, const char* card_path, u16& attributes)
{
    if (!s_started)
    {
        return false;
    }

    ScopedLock lock{ s_lock };
    if (!card_idle())
    {
        return false;
    }

    s32 result = 0;
    const int issued = mcGetDir(libmc_port(port), kNoSlot, card_path, 0, 1, s_entry);
    if (!path_command(issued, result) || result != 1)
    {
        return false;
    }

    attributes = s_entry[0].AttrFile;
    return true;
}

} // namespace

EMBER_COLD_FN bool start_memory_cards()
{
    EMBER_VERIFY_MSG(!s_started, "start_memory_cards called twice");
    const u64 start = time::now();

    if (!iop::module_manager().require(iop::ModuleId::Mcserv) || !iop::module_manager().is_resident(kMcServer))
    {
        log::error(log::Channel::Fs, "memory cards: the card drivers did not start");
        return false;
    }

    const int init = mcInit(MC_TYPE_MC);
    if (init < 0)
    {
        log::error(log::Channel::Fs, "memory cards: mcInit failed (%d)", init);
        return false;
    }

    if (!s_lock.init("memory card"))
    {
        return false;
    }

    s_started = true;
    mount(memory_card_prefix(MemoryCardPort::Port0), Device::MemoryCard, memory_card_root(MemoryCardPort::Port0));
    mount(memory_card_prefix(MemoryCardPort::Port1), Device::MemoryCard, memory_card_root(MemoryCardPort::Port1));

    log::info(log::Channel::Fs, "memory cards: drivers up in %u ms (mcInit %d)",
              static_cast<u32>(time::ticks_to_ms(time::now() - start)), init);
    return true;
}

bool memory_cards_started()
{
    return s_started;
}

MemoryCardInfo probe_memory_card(MemoryCardPort port)
{
    if (!s_started)
    {
        detail::MemoryCardTracker& tracker = s_trackers[memory_card_index(port)];
        detail::card_tracker_no_driver(tracker);
        return detail::card_tracker_info(tracker, port);
    }

    ScopedLock lock{ s_lock };
    return probe_locked(port);
}

bool format_memory_card(MemoryCardPort port, u32 generation)
{
    if (!s_started)
    {
        return false;
    }

    ScopedLock lock{ s_lock };
    const MemoryCardInfo before = probe_locked(port);
    if (before.state != MemoryCardState::Unformatted || before.generation != generation)
    {
        return false;
    }

    s32 result = 0;
    const bool finished = finish(mcFormat(libmc_port(port), kNoSlot), kFormatMs, result);
    stamp_write();
    if (!finished || result != 0)
    {
        s_trackers[memory_card_index(port)].last_result = result;
        return false;
    }

    detail::card_tracker_formatted(s_trackers[memory_card_index(port)]);
    probe_locked(port); // settles the new file system's free space
    return true;
}

EMBER_COLD_FN void settle_memory_cards()
{
    if (!s_started)
    {
        return;
    }

    u64 last_write = 0;
    {
        ScopedLock lock{ s_lock };
        last_write = s_last_write;
    }

    if (last_write == 0)
    {
        return;
    }

    const u64 settled = last_write + time::ms_to_ticks(kMemoryCardSettleMs);
    const u64 now = time::now();
    if (now >= settled)
    {
        return;
    }

    log::info(log::Channel::Fs, "memory cards: waiting %u ms after the last write before exiting",
              static_cast<u32>(time::ticks_to_ms(settled - now)));
    while (time::now() < settled)
    {
        sleep_us(100'000);
    }
}

namespace detail
{

const char* card_path(const char* device_path, MemoryCardPort& port)
{
    if (std::strncmp(device_path, "mc", 2) != 0 || device_path[3] != ':')
    {
        return nullptr;
    }

    if (device_path[2] == '0')
    {
        port = MemoryCardPort::Port0;
    }
    else if (device_path[2] == '1')
    {
        port = MemoryCardPort::Port1;
    }
    else
    {
        return nullptr;
    }

    const char* path = device_path + 4;
    return *path == '\0' ? "/" : path;
}

s32 card_open(MemoryCardPort port, const char* card_path, OpenMode mode)
{
    if (!s_started)
    {
        return -1;
    }

    ScopedLock lock{ s_lock };
    if (!card_idle() || s_open_files >= kMaxOpenFiles)
    {
        return -1;
    }

    s32 result = 0;
    if (mode == OpenMode::Truncate)
    {
        // No O_TRUNC: an existing file goes first.
        const bool deleted = path_command(mcDelete(libmc_port(port), kNoSlot, card_path), result);
        stamp_write();
        if (!deleted || (result != 0 && result != kResultNoEntry))
        {
            return -1;
        }
    }

    const int flags = mode == OpenMode::Read ? kOpenRead : kOpenWrite | kOpenCreate;
    if (!path_command(mcOpen(libmc_port(port), kNoSlot, card_path, flags), result) || result < 0)
    {
        return -1;
    }

    const s32 fd = result;
    if (mode == OpenMode::Append && (!path_command(mcSeek(fd, 0, kSeekEnd), result) || result < 0))
    {
        path_command(mcClose(fd), result);
        return -1;
    }

    if (mode != OpenMode::Read)
    {
        for (s32& writing : s_writing)
        {
            if (writing < 0)
            {
                writing = fd;
                break;
            }
        }
    }

    ++s_open_files;
    return fd;
}

bool card_close(s32 fd)
{
    ScopedLock lock{ s_lock };
    EMBER_ASSERT(s_open_files > 0);
    --s_open_files;

    s32 result = 0;
    const bool closed = card_idle() && path_command(mcClose(fd), result) && result >= 0;
    for (s32& writing : s_writing)
    {
        if (writing == fd)
        {
            writing = -1;
            stamp_write(); // the close commits what MCMAN cached
        }
    }
    return closed;
}

s64 card_read(s32 fd, void* dst, u32 bytes)
{
    ScopedLock lock{ s_lock };
    u8* out = static_cast<u8*>(dst);
    u32 done = 0;

    while (done < bytes)
    {
        const u32 chunk = bytes - done < kBounceBytes ? bytes - done : kBounceBytes;
        s32 result = 0;
        if (!card_idle() || !path_command(mcRead(fd, s_bounce, static_cast<int>(chunk)), result) || result < 0)
        {
            return done > 0 ? static_cast<s64>(done) : -1;
        }

        std::memcpy(out + done, s_bounce, static_cast<usize>(result));
        done += static_cast<u32>(result);
        if (static_cast<u32>(result) < chunk)
        {
            break; // the end of the file
        }
    }

    return static_cast<s64>(done);
}

s64 card_write(s32 fd, const void* src, u32 bytes)
{
    ScopedLock lock{ s_lock };
    const u8* in = static_cast<const u8*>(src);
    u32 done = 0;

    while (done < bytes)
    {
        const u32 chunk = bytes - done < kBounceBytes ? bytes - done : kBounceBytes;
        std::memcpy(s_bounce, in + done, chunk);

        s32 result = 0;
        const bool wrote = card_idle() && path_command(mcWrite(fd, s_bounce, static_cast<int>(chunk)), result);
        stamp_write();
        if (!wrote || result != static_cast<s32>(chunk))
        {
            const u32 partial = result > 0 ? static_cast<u32>(result) : 0;
            return done + partial > 0 ? static_cast<s64>(done + partial) : -1;
        }

        done += chunk;
    }

    return static_cast<s64>(done);
}

s64 card_seek(s32 fd, s64 offset, bool from_end)
{
    if (offset < 0 || offset > 0x7FFFFFFF)
    {
        return -1;
    }

    ScopedLock lock{ s_lock };
    if (!card_idle())
    {
        return -1;
    }

    s32 result = 0;
    if (!path_command(mcSeek(fd, static_cast<int>(offset), from_end ? kSeekEnd : kSeekSet), result))
    {
        return -1;
    }
    return result;
}

bool card_file_exists(MemoryCardPort port, const char* card_path)
{
    u16 attributes = 0;
    return get_entry(port, card_path, attributes) && (attributes & sceMcFileAttrFile) != 0;
}

bool card_directory_exists(MemoryCardPort port, const char* card_path)
{
    if (std::strcmp(card_path, "/") == 0)
    {
        return probe_memory_card(port).state == MemoryCardState::Ready;
    }

    u16 attributes = 0;
    return get_entry(port, card_path, attributes) && (attributes & sceMcFileAttrSubdir) != 0;
}

bool card_make_directory(MemoryCardPort port, const char* card_path)
{
    if (!s_started)
    {
        return false;
    }

    {
        ScopedLock lock{ s_lock };
        if (!card_idle())
        {
            return false;
        }

        s32 result = 0;
        path_command(mcMkDir(libmc_port(port), kNoSlot, card_path), result);
        stamp_write();
    }

    return card_directory_exists(port, card_path);
}

bool card_remove(MemoryCardPort port, const char* card_path)
{
    if (!s_started)
    {
        return false;
    }

    ScopedLock lock{ s_lock };
    if (!card_idle())
    {
        return false;
    }

    s32 result = 0;
    const bool deleted = path_command(mcDelete(libmc_port(port), kNoSlot, card_path), result);
    stamp_write();
    return deleted && result == 0;
}

} // namespace detail
} // namespace ember::sys::fs
