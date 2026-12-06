// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: boot.cpp
// Brief: The PC boot (engine/sys/boot.hpp): there is no IOP. The profile is always HostFs, the
//        executable's own file system, whatever argv says.
// ================================================================================================

#include "ember/engine/sys/boot.hpp"

#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"

namespace ember::sys
{

EMBER_COLD_FN bool boot(int argc, char** argv)
{
    LaunchPath launch;
    parse_launch_path(argc > 0 ? argv[0] : nullptr, launch);

    BootProfile ignored = BootProfile::HostFs;
    if (detail::parse_boot_profile_override(argc, argv, ignored))
    {
        log::info(log::Channel::Sys, "--boot-profile %s ignored: PC always boots from its own file system",
                  boot_profile_name(ignored));
    }

    detail::set_boot_state(launch, BootProfile::HostFs);
    return true;
}

EMBER_COLD_FN usize release_boot_data()
{
    return mem::release_boot_data(); // 0: no boot data on PC
}

} // namespace ember::sys
