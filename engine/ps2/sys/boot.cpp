// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: boot.cpp
// Brief: The PS2 boot (engine/sys/boot.hpp): picks the boot profile from argv[0] and boots the
//        IOP with it (engine/ps2/sys/iop/module_manager.hpp).
//
// PCSX2 passes host: and the ELF's path as argv[0], but with -gameargs (ember-run's program
// arguments) argv[0] is the first argument, and some launchers pass no argv at all. Without a
// device prefix the boot takes host: if it answers (PCSX2's HostFs, ps2link); on a console without
// one ROM FILEIO fails at once, and the boot takes the console default, USB.
//
// The boot asks host: in every case, before any IOP reset: when nothing answers, nothing reads
// stdout either (a standalone console), so the log's stdout sink goes off (core.md §2). PCSX2 runs
// with --boot-profile usb|hdd|disc keep it: their HostFs still answers.
// ================================================================================================

#include "ember/engine/sys/boot.hpp"

#include "ember/engine/log.hpp"
#include "ember/engine/ps2/sys/fs/host.hpp"
#include "ember/engine/ps2/sys/iop/module_manager.hpp"

namespace ember::sys
{

EMBER_COLD_FN bool boot(int argc, char** argv)
{
    // Before any IOP reset: the reset drops the launcher's mounts, not this string.
    LaunchPath launch;
    const char* argv0 = argc > 0 ? argv[0] : nullptr;
    if (!parse_launch_path(argv0, launch))
    {
        log::warning(log::Channel::Sys, "Launch path %s: folder longer than %u characters; using the root", argv0,
                     kMaxExecutableFolderChars);
    }

    const bool host_answered = fs::detail::host_answers();
    BootProfile profile = launch.profile;
    const char* reason = "launch path";

    if (detail::parse_boot_profile_override(argc, argv, profile))
    {
        reason = "--boot-profile";
    }
    else if (!launch.recognised)
    {
        profile = host_answered ? BootProfile::HostFs : BootProfile::Usb;
        reason = profile == BootProfile::HostFs ? "host: answered" : "no launch path, host: silent";
    }

    // Logged first, so a debug link that does read stdout sees why the rest went quiet.
    if (!log::detail::stdout_wanted(kPlatform, host_answered))
    {
        log::info(log::Channel::Sys, "host: is silent; logging to stdout is off");
        log::set_stdout_enabled(false);
    }

    detail::set_boot_state(launch, profile);
    log::info(log::Channel::Sys, "Boot profile %s (%s); launched from %s, folder \"%s\"%s%s",
              boot_profile_name(profile), reason, argv0 != nullptr && launch.recognised ? argv0 : "?",
              launch.executable_folder.c_str(), launch.hdd_partition.empty() ? "" : ", partition ",
              launch.hdd_partition.c_str());

    return iop::module_manager().boot(profile);
}

EMBER_COLD_FN usize release_boot_data()
{
    const usize released = iop::module_manager().release_boot_data();
    log::info(log::Channel::Iop, "IOP boot data: %zu bytes returned to the heap", released);
    return released;
}

} // namespace ember::sys
