// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: path.cpp
// Brief: fs's shared half (engine/sys/fs.hpp): engine path rules, the mount table, init/shutdown,
//        exists and remove. The device calls are per platform (engine/sys/fs/native.hpp).
//
// The path rules are derived from doom3-bfg-ps2: src/ps2/system/filesystem.cpp (Components): every
// component non-empty and printable, no ".", "..", ':' or '\'.
// ================================================================================================

#include "ember/engine/sys/fs.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/sys/fs/native.hpp"

#include <string_view>

namespace ember::sys::fs
{
namespace
{

struct Mount
{
    FixedString<kMaxMountPrefixChars + 1> prefix; // empty: a free entry
    Device device = Device::Host;
    PathString root;
};

static Mount s_mounts[kMaxMounts];
static bool s_initialized = false;
static bool s_native_ready = false;

bool is_component_char(char c)
{
    return c > 0x20 && c < 0x7F && c != ':' && c != '\\' && c != '/';
}

// Components separated by single '/', each non-empty, printable, and not "." or "..". A trailing
// '/' is allowed only when allow_trailing_separator is set (mount prefixes end with one).
bool valid_components(std::string_view text, bool allow_trailing_separator)
{
    if (text.empty())
    {
        return true;
    }

    usize start = 0;
    while (start < text.size())
    {
        usize end = start;
        while (end < text.size() && text[end] != '/')
        {
            if (!is_component_char(text[end]) && text[end] != ' ')
            {
                return false;
            }
            ++end;
        }

        const std::string_view component = text.substr(start, end - start);
        if (component.empty() || component == "." || component == ".." || component.front() == ' ')
        {
            return false;
        }

        if (end == text.size())
        {
            return true;
        }

        start = end + 1; // past the '/'
        if (start == text.size())
        {
            return allow_trailing_separator;
        }
    }

    return true;
}

bool valid_prefix(std::string_view prefix)
{
    return !prefix.empty() && prefix.size() <= kMaxMountPrefixChars && prefix.back() == '/' &&
           valid_components(prefix, true);
}

bool valid_root(std::string_view root)
{
    if (root.empty() || root.size() > kMaxPathChars)
    {
        return false;
    }

    const char last = root.back();
    return last == ':' || last == '/' || last == '\\';
}

Mount* find_mount(std::string_view prefix)
{
    for (Mount& mount : s_mounts)
    {
        if (!mount.prefix.empty() && mount.prefix.view() == prefix)
        {
            return &mount;
        }
    }
    return nullptr;
}

} // namespace

EMBER_COLD_FN const char* device_name(Device device)
{
    switch (device)
    {
    case Device::Host: return "host";
    case Device::Usb: return "usb";
    case Device::Hdd: return "hdd";
    case Device::Disc: return "disc";
    case Device::MemoryCard: return "memory card";
    case Device::Count: break;
    }
    return "?";
}

bool is_valid_path(const char* path)
{
    return path != nullptr && valid_components(std::string_view{ path }, true);
}

bool mount(const char* prefix, Device device, const char* device_root)
{
    if (prefix == nullptr || device_root == nullptr)
    {
        return false;
    }

    const std::string_view prefix_view{ prefix };
    const std::string_view root_view{ device_root };
    if (!valid_prefix(prefix_view) || !valid_root(root_view))
    {
        log::error(log::Channel::Fs, "mount \"%s\" -> \"%s\": malformed prefix or root", prefix, device_root);
        return false;
    }

    Mount* entry = find_mount(prefix_view);
    for (Mount& free_entry : s_mounts)
    {
        if (entry == nullptr && free_entry.prefix.empty())
        {
            entry = &free_entry;
        }
    }

    if (entry == nullptr)
    {
        log::error(log::Channel::Fs, "mount \"%s\": the table is full (%u mounts)", prefix, kMaxMounts);
        return false;
    }

    entry->prefix.assign(prefix_view);
    entry->device = device;
    entry->root.assign(root_view);
    return true;
}

bool unmount(const char* prefix)
{
    Mount* entry = prefix != nullptr ? find_mount(std::string_view{ prefix }) : nullptr;
    if (entry == nullptr)
    {
        return false;
    }

    entry->prefix.clear();
    entry->root.clear();
    return true;
}

bool resolve(const char* path, ResolvedPath& out)
{
    if (!is_valid_path(path))
    {
        return false;
    }

    const std::string_view view{ path };
    const Mount* best = nullptr;

    for (const Mount& mount : s_mounts)
    {
        if (mount.prefix.empty() || !view.starts_with(mount.prefix.view()))
        {
            continue;
        }

        if (best == nullptr || mount.prefix.size() > best->prefix.size())
        {
            best = &mount;
        }
    }

    if (best == nullptr)
    {
        return false;
    }

    out.device = best->device;
    out.root_length = static_cast<u16>(best->root.size());
    out.path.assign(best->root.view());
    return out.path.append(view.substr(best->prefix.size()));
}

bool exists(const char* path)
{
    ResolvedPath resolved;
    return resolve(path, resolved) && detail::native_file_exists(resolved.path.c_str());
}

bool remove(const char* path)
{
    ResolvedPath resolved;
    return resolve(path, resolved) && remove(resolved);
}

bool exists(const ResolvedPath& path)
{
    return detail::native_file_exists(path.path.c_str());
}

bool remove(const ResolvedPath& path)
{
    return !detail::write_fault_blocks(path.device) && detail::native_remove(path.path.c_str());
}

bool directory_exists(const ResolvedPath& path)
{
    return detail::native_directory_exists(path.path.c_str());
}

bool make_directory(const ResolvedPath& path)
{
    return !detail::write_fault_blocks(path.device) && detail::native_make_directory(path.path.c_str());
}

bool remove_directory(const char* path)
{
    ResolvedPath resolved;
    return resolve(path, resolved) && resolved.path.size() > resolved.root_length &&
           detail::native_remove_directory(resolved.path.c_str());
}

EMBER_COLD_FN bool init(const Config& config)
{
    EMBER_VERIFY_MSG(!s_initialized, "fs::init called twice");

    if (!s_native_ready)
    {
        // Once per run: the PS2 starts fileXio here when the boot profile did not.
        if (!detail::native_init())
        {
            log::error(log::Channel::Fs, "the file system did not start");
            return false;
        }
        s_native_ready = true;
    }

    if (config.data_probe != nullptr && !is_valid_path(config.data_probe))
    {
        fatal_error("data probe \"%s\" is not an engine-relative path", config.data_probe);
    }

    detail::Roots roots;
    s_initialized = true;
    if (!detail::native_find_roots(config, roots))
    {
        log::warning(log::Channel::Fs, "no data root; data/ and user/ are not mounted");
        detail::log_file_unavailable("there is no data root");
        return false;
    }

    mount("data/", roots.data_device, roots.data_root.c_str());
    switch (roots.user)
    {
    case detail::UserRoot::SameAsData: mount("user/", roots.data_device, roots.data_root.c_str()); break;
    case detail::UserRoot::Own: mount("user/", roots.user_device, roots.user_root.c_str()); break;
    case detail::UserRoot::None: break;
    }

    if (roots.user == detail::UserRoot::None)
    {
        log::info(log::Channel::Fs, "data/ is %s (%s), user/ is not mounted (read-only data)", roots.data_root.c_str(),
                  device_name(roots.data_device));
        detail::log_file_unavailable("user/ is not mounted (read-only data)");
        return true;
    }

    const bool own = roots.user == detail::UserRoot::Own;
    log::info(log::Channel::Fs, "data/ is %s (%s), user/ is %s (%s)", roots.data_root.c_str(),
              device_name(roots.data_device), own ? roots.user_root.c_str() : roots.data_root.c_str(),
              device_name(own ? roots.user_device : roots.data_device));
    detail::attach_log_file();
    return true;
}

EMBER_COLD_FN void shutdown()
{
    if (!s_initialized)
    {
        return;
    }

    // The log file's appender and its writer go first: the heap ledger check follows.
    detail::detach_log_file();

    for (Mount& mount : s_mounts)
    {
        mount.prefix.clear();
        mount.root.clear();
    }
    detail::native_shutdown();
    s_initialized = false;
}

bool initialized()
{
    return s_initialized;
}

} // namespace ember::sys::fs
