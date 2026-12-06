// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: boot.cpp
// Brief: The launch path parser and the boot state (engine/sys/boot.hpp), shared by both
//        platforms; boot() itself is per platform (engine/ps2/sys/boot.cpp, engine/pc/sys/boot.cpp).
//
// Derived from doom3-bfg-ps2: src/ps2/system/iop_boot.cpp (PartitionFromPath, ElfFolderFromPath,
// LaunchedFromUsb). Loaders spell the device their own way ("mass:/APPS/G/x.elf",
// "mass0:APPS/G/x.elf", "hdd0:+GAME:pfs:/...", the browser's "hdd0:/+GAME/...") and an IOP reset
// renumbers USB drives, so only what follows the last ':' is the folder.
// ================================================================================================

#include "ember/engine/sys/boot.hpp"

#include "ember/engine/log.hpp"

#include <cstring>
#include <string_view>

namespace ember::sys
{
namespace
{

static LaunchPath s_launch_path;
static BootProfile s_boot_profile = BootProfile::HostFs;

bool is_separator(char c)
{
    return c == '/' || c == '\\';
}

bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

// "<name>:" or "<name><digit>:" at the start of the path.
bool has_device(const char* path, std::string_view name)
{
    if (std::strncmp(path, name.data(), name.size()) != 0)
    {
        return false;
    }

    const char* rest = path + name.size();
    return rest[0] == ':' || (is_digit(rest[0]) && rest[1] == ':');
}

bool is_hdd_path(const char* path)
{
    return std::strncmp(path, "hdd0:", 5) == 0 || std::strncmp(path, "hdd1:", 5) == 0;
}

// The ELF loader's form (hdd0:+GAME:pfs:/dir/x.elf) and the browser's (hdd0:/+GAME/dir/x.elf)
// both name the launch partition; a bare pfsN: path cannot.
EMBER_COLD_FN void parse_hdd_partition(const char* path, LaunchPath& out)
{
    if (!is_hdd_path(path))
    {
        return;
    }

    const char* start = path + 5;
    while (is_separator(*start))
    {
        ++start;
    }

    const char* end = start;
    while (*end != '\0' && *end != ':' && !is_separator(*end))
    {
        ++end;
    }

    const usize length = static_cast<usize>(end - start);
    if (length == 0 || length > kMaxHddPartitionChars - 5 || *end == '\0')
    {
        return;
    }

    if (*end == ':' && !has_device(end + 1, "pfs"))
    {
        return;
    }

    out.hdd_partition.assign(std::string_view{ path, 5 });
    out.hdd_partition.append(std::string_view{ start, length });
}

EMBER_COLD_FN bool parse_executable_folder(const char* argv0, LaunchPath& out)
{
    const char* path = argv0;
    for (const char* cursor = argv0; *cursor != '\0'; ++cursor)
    {
        if (*cursor == ':')
        {
            path = cursor + 1;
        }
    }

    // The browser form puts the APA partition in the first component, which is not part of the
    // folder inside PFS. The last-colon rule handled the loader's form.
    if (is_hdd_path(argv0) && std::strchr(argv0 + 5, ':') == nullptr)
    {
        path = argv0 + 5;
        while (is_separator(*path))
        {
            ++path;
        }

        while (*path != '\0' && !is_separator(*path))
        {
            ++path;
        }
    }

    // The folder ends at the last separator; without one the executable sits at the root.
    const char* folder_end = path;
    for (const char* cursor = path; *cursor != '\0'; ++cursor)
    {
        if (is_separator(*cursor))
        {
            folder_end = cursor;
        }
    }

    // A name at a time, which drops leading, doubled and trailing separators.
    for (const char* cursor = path; cursor < folder_end;)
    {
        if (is_separator(*cursor))
        {
            ++cursor;
            continue;
        }

        const char* name_end = cursor;
        while (name_end < folder_end && !is_separator(*name_end))
        {
            ++name_end;
        }

        out.executable_folder.append('/');
        if (!out.executable_folder.append(std::string_view{ cursor, static_cast<usize>(name_end - cursor) }))
        {
            out.executable_folder.clear();
            return false;
        }
        cursor = name_end;
    }

    if (out.executable_folder.truncated())
    {
        out.executable_folder.clear();
        return false;
    }

    return true;
}

} // namespace

EMBER_COLD_FN const char* boot_profile_name(BootProfile profile)
{
    switch (profile)
    {
    case BootProfile::HostFs: return "host";
    case BootProfile::Usb: return "usb";
    case BootProfile::Hdd: return "hdd";
    case BootProfile::Disc: return "disc";
    }
    return "?";
}

EMBER_COLD_FN bool parse_launch_path(const char* argv0, LaunchPath& out)
{
    out = LaunchPath{};
    if (argv0 == nullptr)
    {
        return true;
    }

    if (has_device(argv0, "host"))
    {
        out.profile = BootProfile::HostFs;
        out.recognised = true;
    }
    else if (has_device(argv0, "mass"))
    {
        out.profile = BootProfile::Usb;
        out.recognised = true;
    }
    else if (is_hdd_path(argv0) || has_device(argv0, "pfs"))
    {
        out.profile = BootProfile::Hdd;
        out.recognised = true;
        parse_hdd_partition(argv0, out);
    }
    else if (has_device(argv0, "cdrom"))
    {
        out.profile = BootProfile::Disc;
        out.recognised = true;
    }

    if (!out.recognised)
    {
        return true; // a program argument, not a path: no folder either
    }

    return parse_executable_folder(argv0, out);
}

const LaunchPath& launch_path()
{
    return s_launch_path;
}

BootProfile boot_profile()
{
    return s_boot_profile;
}

namespace detail
{

EMBER_COLD_FN bool parse_boot_profile_override(int argc, const char* const* argv, BootProfile& out)
{
    bool found = false;

    for (int i = 0; i + 1 < argc; ++i)
    {
        if (std::strcmp(argv[i], "--boot-profile") != 0)
        {
            continue;
        }

        const std::string_view name{ argv[i + 1] };
        constexpr BootProfile kProfiles[] = { BootProfile::HostFs, BootProfile::Usb, BootProfile::Hdd,
                                              BootProfile::Disc };
        bool known = false;

        for (const BootProfile profile : kProfiles)
        {
            if (name == boot_profile_name(profile))
            {
                out = profile;
                found = true;
                known = true;
            }
        }

        if (!known)
        {
            log::warning(log::Channel::Sys, "--boot-profile %s: not one of host, usb, hdd, disc; ignored", argv[i + 1]);
        }
    }

    return found;
}

EMBER_COLD_FN void set_boot_state(const LaunchPath& launch, BootProfile profile)
{
    s_launch_path = launch;
    s_boot_profile = profile;
}

} // namespace detail

} // namespace ember::sys
