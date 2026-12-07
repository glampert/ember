// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: cdvd.cpp
// Brief: The CD/DVD drive behind fs's disc device (cdvd.hpp): libcdvd's sceCdRead as the
//        DiscReader's sector source.
//
// Derived from quake2-ps2: src/ps2/fs/cdvd_device.cpp (Mount, ReadSectors). What the drive needs
// (ps2-platform.md, iop.md):
//   - sceCdInit binds its RPC in a loop and never returns without CDVDFSV: the ROM's driver set
//     (CDVDMAN, CDVDFSV) is checked first. Every Disc boot resets the IOP, which reloads it (OPL
//     swaps in its own).
//   - sceCdRead only starts a read, and returns 0 while the drive is not ready or another command
//     is in flight: wait and try again. The DiscReader's mutex makes this device the only caller.
//   - sceCdSync(0) spins on the RPC's status, and the EE has no time slicing: a waiter would keep
//     every lower-priority thread off the CPU, the loader's included. Poll sceCdSync(1) and sleep.
//     Unlike quake2 the wait is bounded: a read that never completes is broken off (sceCdBreak).
//   - libcdvd writes back and invalidates the destination itself; the DiscReader hands it only
//     64-byte-aligned memory.
// ================================================================================================

#include "ember/engine/ps2/sys/fs/cdvd.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/containers/fixed_string.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/ps2/sys/iop/module_manager.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/time/time.hpp"

#include <libcdvd.h>

#include <cstring>

namespace ember::sys::fs::detail
{
namespace
{

constexpr const char* kCdvdServer = "cdvd_ee_driver"; // CDVDFSV's IRX name

constexpr u32 kDiscWaitMs = 10'000;
constexpr u32 kDiscPollUs = 100'000;
constexpr u32 kNotReadyMs = 20'000;
constexpr u32 kSyncMs = 10'000;
constexpr u32 kBreakMs = 1'000;
constexpr u32 kPollUs = 1'000;
constexpr u32 kReadAttempts = 4;
constexpr u8 kDriveTryCount = 8;

static DiscReader s_reader;
static sceCdRMode s_mode;
static bool s_drive_ready = false;
static FixedString<96> s_status{ "not searched" };

u64 deadline_after(u32 ms)
{
    return time::now() + time::ms_to_ticks(ms);
}

// Waits out the command in flight; false at the deadline.
bool wait_for_drive(u32 ms)
{
    const u64 deadline = deadline_after(ms);
    while (sceCdSync(1) != 0)
    {
        if (time::now() >= deadline)
        {
            return false;
        }
        sleep_us(kPollUs);
    }
    return true;
}

// The DiscReader's sector source. Called with the reader's mutex held, from the main thread or
// the loader: no logging.
bool read_sectors(void*, u32 lba, u32 count, void* dst)
{
    for (u32 attempt = 0; attempt < kReadAttempts; ++attempt)
    {
        // 0 is "not ready" or "busy": a disc still spinning up.
        const u64 not_ready_deadline = deadline_after(kNotReadyMs);
        while (sceCdRead(lba, count, dst, &s_mode) == 0)
        {
            if (time::now() >= not_ready_deadline)
            {
                return false;
            }
            sleep_us(kPollUs);
        }

        if (!wait_for_drive(kSyncMs))
        {
            // Never hand back a destination the drive may still write: break the read off.
            sceCdBreak();
            wait_for_drive(kBreakMs);
            return false;
        }

        if (sceCdGetError() == SCECdErNO)
        {
            return true;
        }
    }
    return false;
}

bool is_dvd(int type)
{
    return type == SCECdPS2DVD || type == SCECdDVDV || type == SCECdDVDVR || type == SCECdDETCTDVDS ||
           type == SCECdDETCTDVDD;
}

const char* media_name(int type)
{
    switch (type)
    {
    case SCECdPS2CD: return "PS2 CD";
    case SCECdPS2CDDA: return "PS2 CD (with audio)";
    case SCECdPS2DVD: return "PS2 DVD";
    case SCECdPSCD:
    case SCECdPSCDDA: return "PS1 CD";
    case SCECdCDDA: return "audio CD";
    case SCECdDVDV:
    case SCECdDVDVR: return "video DVD";
    default: return "disc";
    }
}

EMBER_COLD_FN bool start_drive()
{
    if (s_drive_ready)
    {
        return true;
    }

    if (!iop::module_manager().is_resident(kCdvdServer))
    {
        s_status.assign("the CD/DVD drivers are not running");
        return false;
    }

    if (sceCdInit(SCECdINIT) == 0)
    {
        s_status.assign("the CD/DVD drivers did not answer");
        return false;
    }

    s_mode.trycount = kDriveTryCount;
    s_mode.spindlctrl = SCECdSpinNom;
    s_mode.datapattern = SCECdSecS2048;
    s_mode.pad = 0;
    s_drive_ready = true;
    return true;
}

} // namespace

EMBER_COLD_FN bool cdvd_mount()
{
    EMBER_VERIFY_MSG(!s_reader.mounted(), "the disc is mounted twice");
    const u64 start = time::now();

    if (!start_drive())
    {
        return false;
    }

    // A disc still spinning up reports "detecting" for a while; no disc reports 0.
    const u64 deadline = deadline_after(kDiscWaitMs);
    int type = sceCdGetDiskType();
    while ((type == SCECdNODISC || (type >= SCECdDETCT && type <= SCECdDETCTDVDD)) && time::now() < deadline)
    {
        sleep_us(kDiscPollUs);
        type = sceCdGetDiskType();
    }

    if (type == SCECdNODISC || type == SCECdGDTFUNCFAIL || (type >= SCECdDETCT && type <= SCECdDETCTDVDD))
    {
        s_status.assign("no disc");
        return false;
    }
    if (type == SCECdIllegalMedia || type == SCECdUNKNOWN)
    {
        s_status.format("a disc the drive will not read (type 0x%02X)", static_cast<u32>(type));
        return false;
    }

    sceCdMmode(is_dvd(type) ? SCECdMmodeDvd : SCECdMmodeCd);
    sceCdDiskReady(0);

    const char* failure = nullptr;
    if (!s_reader.mount({ &read_sectors, nullptr }, &failure))
    {
        s_status.format("%s: %s", media_name(type), failure);
        return false;
    }

    const DiscStats stats = s_reader.stats();
    s_status.format("%s, %u files in %u folders", media_name(type), stats.files, stats.directories);
    log::info(log::Channel::Fs, "disc: %s, %u KiB of index, mounted in %u ms", s_status.c_str(),
              (stats.index_bytes + 1023) / 1024, static_cast<u32>(time::ticks_to_ms(time::now() - start)));
    return true;
}

EMBER_COLD_FN void cdvd_unmount()
{
    if (s_reader.mounted())
    {
        s_reader.unmount();
        s_status.assign("not searched");
    }
}

const char* cdvd_status()
{
    return s_status.c_str();
}

DiscReader& disc_reader()
{
    return s_reader;
}

const char* disc_relative_path(const char* device_path)
{
    for (const char* device : { "cdrom0:", "cdrom:" })
    {
        const usize length = std::strlen(device);
        if (std::strncmp(device_path, device, length) == 0)
        {
            return device_path + length; // the reader drops leading separators
        }
    }
    return nullptr;
}

} // namespace ember::sys::fs::detail
