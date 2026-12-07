// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: data_root.cpp
// Brief: The PS2 search for the data root (engine/sys/fs/native.hpp, system.md §3.2), by boot
//        profile: host: as it is; USB units mass0-9: polled until a deadline; HDD partitions
//        mounted at pfs0: one at a time, then USB when no partition holds the data.
//
// Derived from doom3-bfg-ps2: src/ps2/system/iop_boot.cpp (ProbePartition, FindOnHdd, FindOnUsb,
// UsbVolumeMounted and the "No game package found" report) and quake2-ps2:
// src/ps2/system/iop_boot.cpp (a launcher's pfs0: mount is dropped first). The module manager
// started the drivers (sys::boot); this only waits for drives, mounts and looks.
//
// Next to the executable first, then the drive's root: a launcher passes the folder the player
// picked. user/ is the data root: every PS2 device fs supports here is writable.
// ================================================================================================

#include "ember/engine/sys/fs/native.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/ps2/sys/iop/module_manager.hpp"
#include "ember/engine/sys/boot.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/time/time.hpp"

#define NEWLIB_PORT_AWARE
#include <fileXio_rpc.h>
#include <hdd-ioctl.h>

#include <string_view>

namespace ember::sys::fs::detail
{
namespace
{

constexpr u32 kUsbUnits = 10;
constexpr u32 kUsbWaitMs = 10'000;
constexpr u32 kUsbWaitStepUs = 100'000;
constexpr const char* kHddMount = "pfs0:";
constexpr int kMountReadWrite = 0; // FIO_MT_RDWR
constexpr const char* kHddDevices[] = { "hdd0:", "hdd1:" };

// A partition listing's entry, written by SIF DMA: it owns whole cache lines, so no neighbour's
// dirty line can be written back over the transfer.
union alignas(64) DirentBuffer
{
    iox_dirent_t entry;
    u8 lines[(sizeof(iox_dirent_t) + 63) & ~usize{ 63 }];
};

static DirentBuffer s_dirent;

struct Search
{
    const char* probe = nullptr; // null: the folder itself must open
    const char* folder = "";     // the executable's folder ("/APPS/GAME"), or "" for the root
    FixedString<256> places;     // for the failure report
    const char* hdd_status = "not searched";
};

// root: a device root ending in ':' or '/'. A hit is the probe opening under it, or with no probe
// the root itself opening as a folder.
bool holds_data(const Search& search, const PathString& root)
{
    if (search.probe == nullptr)
    {
        return native_directory_exists(root.c_str());
    }

    PathString candidate{ root.view() };
    return candidate.append(search.probe) && native_file_exists(candidate.c_str());
}

void note_place(Search& search, const char* place)
{
    if (!search.places.empty())
    {
        search.places.append(", ");
    }
    search.places.append(place);
}

// "<device><folder>/": "mass0:/APPS/GAME/", "pfs0:/".
void make_root(const char* device, const char* folder, PathString& out)
{
    out.assign(device);
    out.append(folder);
    out.append('/');
}

// ------------------------------------------------------------------------------------------------
// USB

EMBER_COLD_FN bool search_usb(Search& search, PathString& out)
{
    const char* const folders[] = { search.folder, "" };
    const u32 folder_count = search.folder[0] != '\0' ? 2 : 1;
    const u64 start = time::now();
    const u64 deadline = start + time::ms_to_ticks(kUsbWaitMs);

    note_place(search, "mass0-9:");

    // A failed open at startup can mean the drive is still mounting: poll until the deadline.
    for (;;)
    {
        for (u32 f = 0; f < folder_count; ++f)
        {
            for (u32 unit = 0; unit < kUsbUnits; ++unit)
            {
                FixedString<8> name;
                name.format("mass%u:", unit);
                make_root(name.c_str(), folders[f], out);
                if (holds_data(search, out))
                {
                    log::info(log::Channel::Fs, "data on %s after %u ms of waiting for USB", out.c_str(),
                              static_cast<u32>(time::ticks_to_ms(time::now() - start)));
                    return true;
                }
            }
        }

        if (time::now() >= deadline)
        {
            return false;
        }

        sleep_us(kUsbWaitStepUs);
    }
}

// FAT volumes behind massN:, for the failure report. Without bdmfs_fatfs there is no mass: device
// to ask (a HostFs boot), and PCSX2 logs every unknown-device open.
EMBER_COLD_FN void list_usb_volumes(FixedString<96>& out)
{
    if (!iop::module_manager().is_loaded(iop::ModuleId::BdmFatfs))
    {
        return;
    }

    for (u32 unit = 0; unit < kUsbUnits; ++unit)
    {
        FixedString<8> root;
        root.format("mass%u:/", unit);
        if (native_directory_exists(root.c_str()))
        {
            out.append_format(" mass%u:", unit);
        }
    }
}

// ------------------------------------------------------------------------------------------------
// HDD

// Mounts the partition at pfs0: and looks in the folder; the mount stays on a hit.
EMBER_COLD_FN bool probe_partition(Search& search, const char* partition, const char* folder, PathString& out)
{
    if (fileXioMount(kHddMount, partition, kMountReadWrite) < 0)
    {
        return false;
    }

    make_root(kHddMount, folder, out);
    if (holds_data(search, out))
    {
        log::info(log::Channel::Fs, "data on %s (HDD partition %s)", out.c_str(), partition);
        return true;
    }

    fileXioUmount(kHddMount);
    return false;
}

// The launch partition's folder, then its root, then every other main PFS partition's folder and
// then their roots. APA subpartitions belong to their main partition.
EMBER_COLD_FN bool search_hdd(Search& search, PathString& out)
{
    if (!iop::module_manager().is_loaded(iop::ModuleId::Pfs))
    {
        search.hdd_status = "drivers not running";
        return false;
    }

    search.hdd_status = "no data on a PFS partition";
    note_place(search, "HDD partitions");

    // A launcher may have left its own pfs0: mount; no mount is the usual answer.
    fileXioUmount(kHddMount);

    const char* launch_partition = launch_path().hdd_partition.c_str();
    if (launch_partition[0] != '\0')
    {
        if (probe_partition(search, launch_partition, search.folder, out))
        {
            return true;
        }

        if (search.folder[0] != '\0' && probe_partition(search, launch_partition, "", out))
        {
            return true;
        }
    }

    const char* const folders[] = { search.folder, "" };
    const u32 folder_count = search.folder[0] != '\0' ? 2 : 1;

    for (u32 f = 0; f < folder_count; ++f)
    {
        for (const char* device : kHddDevices)
        {
            const int status = fileXioDevctl(device, HDIOC_STATUS, nullptr, 0, nullptr, 0);
            if (status != 0)
            {
                if (f == 0)
                {
                    log::info(log::Channel::Fs, "%s unavailable (status %d)", device, status);
                }
                continue;
            }

            const int directory = fileXioDopen(device);
            if (directory < 0)
            {
                continue;
            }

            while (fileXioDread(directory, &s_dirent.entry) > 0)
            {
                const iox_dirent_t& entry = s_dirent.entry;
                if (entry.stat.mode != APA_TYPE_PFS || (entry.stat.attr & APA_FLAG_SUB) != 0)
                {
                    continue;
                }

                FixedString<48> partition;
                partition.format("%s%.*s", device, APA_IDMAX, entry.name);
                if (partition.view() == std::string_view{ launch_partition })
                {
                    continue;
                }

                if (probe_partition(search, partition.c_str(), folders[f], out))
                {
                    fileXioDclose(directory);
                    return true;
                }
            }

            fileXioDclose(directory);
        }
    }

    return false;
}

[[noreturn]] EMBER_COLD_FN void no_data_found(const Search& search)
{
    FixedString<96> volumes;
    list_usb_volumes(volumes);

    const LaunchPath& launch = launch_path();
    fatal_error("No game data found!\n"
                "Looked for %s next to the executable or at a drive's root,\n"
                "on a FAT32/exFAT USB drive or an APA/PFS partition.\n"
                "Boot profile: %s; folder \"%s\"%s%s\n"
                "Looked in: %s\n"
                "HDD: %s\n"
                "USB volumes mounted:%s",
                search.probe, boot_profile_name(boot_profile()), launch.executable_folder.c_str(),
                launch.hdd_partition.empty() ? "" : ", partition ", launch.hdd_partition.c_str(),
                search.places.empty() ? "nowhere" : search.places.c_str(), search.hdd_status,
                volumes.empty() ? " none" : volumes.c_str());
}

} // namespace

EMBER_COLD_FN bool native_find_roots(const Config& config, Device& data_device, PathString& data_root,
                                     Device& user_device, PathString& user_root)
{
    user_device = Device::Host;
    user_root.clear();

    Search search;
    search.probe = config.data_probe;
    search.folder = launch_path().executable_folder.c_str();

    switch (boot_profile())
    {
    case BootProfile::HostFs:
        // host: is the executable's folder under PCSX2 and the host's working folder under ps2link.
        data_device = Device::Host;
        data_root.assign("host:");
        note_place(search, "host:");
        if (holds_data(search, data_root))
        {
            return true;
        }
        break;

    case BootProfile::Hdd:
        data_device = Device::Hdd;
        if (search_hdd(search, data_root))
        {
            return true;
        }

        // A launch from the HDD with no drive or no data on it: USB, whose drivers an HDD boot
        // left stopped (D-46).
        if (!iop::module_manager().require(iop::ModuleId::BdmFatfs) ||
            !iop::module_manager().require(iop::ModuleId::UsbmassBd))
        {
            log::error(log::Channel::Fs, "the USB drivers didn't start");
            break;
        }
        [[fallthrough]];

    case BootProfile::Usb:
        data_device = Device::Usb;
        if (search_usb(search, data_root))
        {
            return true;
        }
        break;

    case BootProfile::Disc:
        log::warning(log::Channel::Fs, "the disc device is not supported yet; no data root");
        return false;
    }

    data_root.clear();
    if (search.probe != nullptr)
    {
        no_data_found(search);
    }

    log::warning(log::Channel::Fs, "no data root; looked in %s", search.places.c_str());
    return false;
}

} // namespace ember::sys::fs::detail
