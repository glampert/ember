// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: boot.hpp
// Brief: The platform boot: where the executable was launched from and, on the PS2, the IOP boot
//        profile that follows from it (system.md §2, D-46).
//
// game::run and the test runner call boot() right after mem::enter_main(). On the PS2 it parses
// argv[0] (before any IOP reset drops the launcher's mounts), picks a BootProfile and hands it to
// sys::iop::ModuleManager (engine/ps2/sys/iop/module_manager.hpp). On PC it records HostFs.
//
// The launch path parser is shared so it is tested on both platforms.
// ================================================================================================
#pragma once

#include "ember/engine/containers/fixed_string.hpp"
#include "ember/engine/types.hpp"

namespace ember::sys
{

// Where a PS2 boot finds its data, and so which IOP drivers it starts:
//   HostFs: host: (PCSX2's HostFs, ps2link). No IOP reset.
//   Usb:    mass0-9: (BDM + FatFs through fileXio). IOP reset.
//   Hdd:    pfs0: on an APA partition (through fileXio), falling back to Usb. IOP reset.
//   Disc:   the disc (ROM CDVDMAN). IOP reset.
// PC always reports HostFs: the executable's own file system.
enum class BootProfile : u8
{
    HostFs,
    Usb,
    Hdd,
    Disc,
};

const char* boot_profile_name(BootProfile profile);

// "hdd0:" plus an APA partition name (APA_IDMAX, 32 characters).
constexpr u32 kMaxHddPartitionChars = 5 + 32;
constexpr u32 kMaxExecutableFolderChars = 127;

struct LaunchPath
{
    BootProfile profile = BootProfile::HostFs; // from the device prefix
    bool recognised = false;                   // false: no device prefix (PCSX2 -gameargs, argc 0)

    // The launch partition ("hdd0:+GAME") from an hdd0:/hdd1: path; empty otherwise, and for a
    // bare pfsN: path.
    FixedString<kMaxHddPartitionChars + 1> hdd_partition;

    // The executable's folder ("/APPS/GAME"): what follows the last ':' up to the last separator,
    // with leading, doubled and trailing separators dropped. Empty for the root.
    FixedString<kMaxExecutableFolderChars + 1> executable_folder;
};

// Parses a launch path (argv[0]). nullptr is the root of an unrecognised device. False when the
// folder is longer than kMaxExecutableFolderChars (the folder is then empty).
bool parse_launch_path(const char* argv0, LaunchPath& out);

// Boots the platform. PS2: picks the profile (the device prefix of argv[0]; without one, host: if
// it answers, else Usb), overridable with `--boot-profile host|usb|hdd|disc`, and boots the IOP
// with it; false when the boot failed. PC: records HostFs; `--boot-profile` is ignored.
bool boot(int argc, char** argv);

const LaunchPath& launch_path();
BootProfile boot_profile(); // always HostFs on PC

// Hands the embedded IOP modules' memory (.bootdata) to the heap and returns its bytes; embedded
// modules not started by then can no longer start. game::run calls it after game.init(). 0 on PC.
usize release_boot_data();

namespace detail
{

// The value of `--boot-profile X`, scanned from argv[0] (PCSX2's -gameargs passes no program
// name). False when absent; an unknown name is logged and ignored.
bool parse_boot_profile_override(int argc, const char* const* argv, BootProfile& out);

// What boot() decided, for launch_path() and boot_profile().
void set_boot_state(const LaunchPath& launch, BootProfile profile);

} // namespace detail
} // namespace ember::sys
