// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: boot_tests.cpp
// Brief: The launch path parser and the --boot-profile override (engine/sys/boot.hpp), on both
//        platforms, with the paths console launchers, ps2link and PCSX2 pass as argv[0].
// ================================================================================================

#include "ember/engine/sys/boot.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;

namespace
{

sys::LaunchPath parse(const char* argv0, bool* fits = nullptr)
{
    sys::LaunchPath launch;
    const bool result = sys::parse_launch_path(argv0, launch);
    if (fits != nullptr)
    {
        *fits = result;
    }
    return launch;
}

} // namespace

EMBER_TEST(Boot, HostPaths)
{
    sys::LaunchPath launch = parse("host:/Users/me/ember/build/runs/x.elf");
    EMBER_CHECK(launch.recognised);
    EMBER_CHECK(launch.profile == sys::BootProfile::HostFs);
    EMBER_CHECK(launch.executable_folder == "/Users/me/ember/build/runs");
    EMBER_CHECK(launch.hdd_partition.empty());

    launch = parse("host:x.elf");
    EMBER_CHECK(launch.profile == sys::BootProfile::HostFs);
    EMBER_CHECK(launch.executable_folder.empty());

    // ps2link spells it host0: on some setups; Windows hosts use backslashes.
    launch = parse("host0:C:\\games\\x.elf");
    EMBER_CHECK(launch.profile == sys::BootProfile::HostFs);
    EMBER_CHECK(launch.executable_folder == "/games");
}

EMBER_TEST(Boot, UsbPaths)
{
    sys::LaunchPath launch = parse("mass:/APPS/GAME/game.elf");
    EMBER_CHECK(launch.recognised);
    EMBER_CHECK(launch.profile == sys::BootProfile::Usb);
    EMBER_CHECK(launch.executable_folder == "/APPS/GAME");

    launch = parse("mass0:APPS/GAME/game.elf");
    EMBER_CHECK(launch.profile == sys::BootProfile::Usb);
    EMBER_CHECK(launch.executable_folder == "/APPS/GAME");

    launch = parse("mass:game.elf");
    EMBER_CHECK(launch.profile == sys::BootProfile::Usb);
    EMBER_CHECK(launch.executable_folder.empty());

    // Not a USB unit: massX: and mass10: are no devices of BDM's.
    EMBER_CHECK(!parse("massX:/game.elf").recognised);
    EMBER_CHECK(!parse("mass10:/game.elf").recognised);
}

EMBER_TEST(Boot, HddPaths)
{
    // The ELF loader's form names the partition and the PFS mount.
    sys::LaunchPath launch = parse("hdd0:+GAME:pfs:/dir/game.elf");
    EMBER_CHECK(launch.recognised);
    EMBER_CHECK(launch.profile == sys::BootProfile::Hdd);
    EMBER_CHECK(launch.hdd_partition == "hdd0:+GAME");
    EMBER_CHECK(launch.executable_folder == "/dir");

    launch = parse("hdd1:__common:pfs0:/APPS/x.elf");
    EMBER_CHECK(launch.hdd_partition == "hdd1:__common");
    EMBER_CHECK(launch.executable_folder == "/APPS");

    // The browser's form puts the partition in the first component.
    launch = parse("hdd0:/+GAME/dir/sub/game.elf");
    EMBER_CHECK(launch.hdd_partition == "hdd0:+GAME");
    EMBER_CHECK(launch.executable_folder == "/dir/sub");

    // A bare pfsN: path cannot name the partition: fs searches them.
    launch = parse("pfs0:/APPS/game.elf");
    EMBER_CHECK(launch.profile == sys::BootProfile::Hdd);
    EMBER_CHECK(launch.hdd_partition.empty());
    EMBER_CHECK(launch.executable_folder == "/APPS");

    // A partition followed by something other than a PFS device, or by nothing, is no launch partition.
    EMBER_CHECK(parse("hdd0:+GAME:mass:/x.elf").hdd_partition.empty());
    EMBER_CHECK(parse("hdd0:+GAME").hdd_partition.empty());

    // Longer than an APA name (32 characters).
    EMBER_CHECK(parse("hdd0:+0123456789012345678901234567890123:pfs:/x.elf").hdd_partition.empty());
}

EMBER_TEST(Boot, DiscPaths)
{
    sys::LaunchPath launch = parse("cdrom0:\\SLUS_000.00;1");
    EMBER_CHECK(launch.recognised);
    EMBER_CHECK(launch.profile == sys::BootProfile::Disc);
    EMBER_CHECK(launch.executable_folder.empty());

    launch = parse("cdrom:\\DATA\\GAME.ELF;1");
    EMBER_CHECK(launch.profile == sys::BootProfile::Disc);
    EMBER_CHECK(launch.executable_folder == "/DATA");
}

EMBER_TEST(Boot, FolderSeparatorsNormalised)
{
    EMBER_CHECK(parse("mass:///APPS//GAME\\\\game.elf").executable_folder == "/APPS/GAME");
    EMBER_CHECK(parse("mass:/APPS/GAME/").executable_folder == "/APPS/GAME");

    // Only what follows the last ':' is the folder.
    EMBER_CHECK(parse("mass0:odd:name/dir/x.elf").executable_folder == "/name/dir");
}

EMBER_TEST(Boot, NoDevice)
{
    bool fits = false;

    // PCSX2's -gameargs passes the arguments with no program name: argv[0] is the first one.
    sys::LaunchPath launch = parse("--frames", &fits);
    EMBER_CHECK(fits);
    EMBER_CHECK(!launch.recognised);
    EMBER_CHECK(launch.profile == sys::BootProfile::HostFs);
    EMBER_CHECK(launch.executable_folder.empty());

    launch = parse(nullptr, &fits);
    EMBER_CHECK(fits);
    EMBER_CHECK(!launch.recognised);

    EMBER_CHECK(!parse("").recognised);
    EMBER_CHECK(!parse("/usr/local/bin/game").recognised); // a PC path
}

EMBER_TEST(Boot, FolderTooLong)
{
    char path[256] = "mass:/";
    for (u32 i = 6; i < 200; ++i)
    {
        path[i] = 'a';
    }
    path[200] = '/';
    path[201] = 'x';
    path[202] = '\0';

    bool fits = true;
    const sys::LaunchPath launch = parse(path, &fits);
    EMBER_CHECK(!fits);
    EMBER_CHECK(launch.recognised);
    EMBER_CHECK(launch.executable_folder.empty());

    // Exactly at the cap fits.
    char at_cap[256] = "mass:/";
    for (u32 i = 0; i < sys::kMaxExecutableFolderChars - 1; ++i)
    {
        at_cap[6 + i] = 'b';
    }
    at_cap[6 + sys::kMaxExecutableFolderChars - 1] = '/';
    at_cap[6 + sys::kMaxExecutableFolderChars] = 'x';
    at_cap[6 + sys::kMaxExecutableFolderChars + 1] = '\0';

    const sys::LaunchPath fitting = parse(at_cap, &fits);
    EMBER_CHECK(fits);
    EMBER_CHECK_EQ(fitting.executable_folder.size(), sys::kMaxExecutableFolderChars);
}

EMBER_TEST(Boot, ProfileOverride)
{
    sys::BootProfile profile = sys::BootProfile::HostFs;

    const char* usb[] = { "--frames", "10", "--boot-profile", "usb" };
    EMBER_CHECK(sys::detail::parse_boot_profile_override(4, usb, profile));
    EMBER_CHECK(profile == sys::BootProfile::Usb);

    const char* hdd[] = { "host:x.elf", "--boot-profile", "hdd" };
    EMBER_CHECK(sys::detail::parse_boot_profile_override(3, hdd, profile));
    EMBER_CHECK(profile == sys::BootProfile::Hdd);

    const char* disc_then_host[] = { "--boot-profile", "disc", "--boot-profile", "host" };
    EMBER_CHECK(sys::detail::parse_boot_profile_override(4, disc_then_host, profile));
    EMBER_CHECK(profile == sys::BootProfile::HostFs); // the last one wins

    // Unknown names and a dangling flag change nothing.
    profile = sys::BootProfile::Disc;
    const char* unknown[] = { "--boot-profile", "floppy" };
    EMBER_CHECK(!sys::detail::parse_boot_profile_override(2, unknown, profile));
    const char* dangling[] = { "--boot-profile" };
    EMBER_CHECK(!sys::detail::parse_boot_profile_override(1, dangling, profile));
    EMBER_CHECK(!sys::detail::parse_boot_profile_override(0, nullptr, profile));
    EMBER_CHECK(profile == sys::BootProfile::Disc);
}

EMBER_TEST(Boot, ProfileNames)
{
    EMBER_CHECK(std::string_view{ sys::boot_profile_name(sys::BootProfile::HostFs) } == "host");
    EMBER_CHECK(std::string_view{ sys::boot_profile_name(sys::BootProfile::Usb) } == "usb");
    EMBER_CHECK(std::string_view{ sys::boot_profile_name(sys::BootProfile::Hdd) } == "hdd");
    EMBER_CHECK(std::string_view{ sys::boot_profile_name(sys::BootProfile::Disc) } == "disc");
}

// The runner booted before the tests: PC always reports HostFs; under ember-run the PS2 does too.
EMBER_TEST(Boot, BootedAsHost)
{
    EMBER_CHECK(sys::boot_profile() == sys::BootProfile::HostFs);
}
