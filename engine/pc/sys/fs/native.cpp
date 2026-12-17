// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: native.cpp
// Brief: fs's PC half (engine/sys/fs/native.hpp): std::FILE and the C library, plus what C does
//        not cover: 64-bit seeks, folders, the executable's folder and the per-user data folder.
//
// Every device is a directory on PC. The data root is the executable's folder, else (with a
// probe) the working folder; user/ is <per-user data>/Ember/<Config::user_folder>/, made on its
// first write: ~/Library/Application Support on macOS, %APPDATA% on Windows, $XDG_DATA_HOME
// (default ~/.local/share) on Linux. Memory card paths (mc0:, mc1:) go to the virtual cards a test
// installed (memory_card.hpp here), and nowhere for games.
// ================================================================================================

#include "ember/engine/sys/fs/native.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/pc/sys/fs/memory_card.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <sys/types.h>

#if EMBER_PLATFORM_WINDOWS
    #define WIN32_LEAN_AND_MEAN
    #define NOMINMAX
    #include <direct.h>
    #include <windows.h>
#else // EMBER_PLATFORM_WINDOWS
    #include <unistd.h>
#endif // EMBER_PLATFORM_WINDOWS

#if EMBER_PLATFORM_MACOS
    #include <climits>
    #include <mach-o/dyld.h>
#endif // EMBER_PLATFORM_MACOS

namespace ember::sys::fs
{

bool detail::NativeFile::valid() const
{
    return file != nullptr;
}

namespace detail
{
namespace
{

EMBER_FORCEINLINE std::FILE* as_file(NativeFile& file)
{
    return static_cast<std::FILE*>(file.file);
}

bool seek_to(std::FILE* file, u64 offset, int whence)
{
#if EMBER_PLATFORM_WINDOWS
    return _fseeki64(file, static_cast<long long>(offset), whence) == 0;
#else  // EMBER_PLATFORM_WINDOWS
    return fseeko(file, static_cast<off_t>(offset), whence) == 0;
#endif // EMBER_PLATFORM_WINDOWS
}

s64 tell(std::FILE* file)
{
#if EMBER_PLATFORM_WINDOWS
    return static_cast<s64>(_ftelli64(file));
#else  // EMBER_PLATFORM_WINDOWS
    return static_cast<s64>(ftello(file));
#endif // EMBER_PLATFORM_WINDOWS
}

// The running executable's folder, with a trailing separator.
EMBER_COLD_FN bool executable_folder(PathString& out)
{
    char path[1024] = {};

#if EMBER_PLATFORM_MACOS
    char raw[1024] = {};
    u32 size = sizeof(raw);
    if (_NSGetExecutablePath(raw, &size) != 0 || realpath(raw, path) == nullptr)
    {
        return false;
    }
#elif EMBER_PLATFORM_WINDOWS
    const DWORD length = GetModuleFileNameA(nullptr, path, sizeof(path));
    if (length == 0 || length >= sizeof(path))
    {
        return false;
    }
#else  // Linux
    const ssize_t length = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (length <= 0)
    {
        return false;
    }
    path[length] = '\0';
#endif // EMBER_PLATFORM_MACOS

    char* last = std::strrchr(path, '/');
#if EMBER_PLATFORM_WINDOWS
    char* last_backslash = std::strrchr(path, '\\');
    if (last == nullptr || (last_backslash != nullptr && last_backslash > last))
    {
        last = last_backslash;
    }
#endif // EMBER_PLATFORM_WINDOWS

    if (last == nullptr)
    {
        return false;
    }

    last[1] = '\0';
    return out.assign(path);
}

EMBER_COLD_FN bool working_folder(PathString& out)
{
    char path[1024] = {};
#if EMBER_PLATFORM_WINDOWS
    if (_getcwd(path, sizeof(path)) == nullptr)
#else  // EMBER_PLATFORM_WINDOWS
    if (getcwd(path, sizeof(path)) == nullptr)
#endif // EMBER_PLATFORM_WINDOWS
    {
        return false;
    }

    return out.assign(path) && out.append('/');
}

// <per-user data>/Ember/<folder>/, the folder's name reduced to portable characters.
EMBER_COLD_FN bool user_data_folder(const char* folder, PathString& out)
{
#if EMBER_PLATFORM_MACOS
    const char* home = std::getenv("HOME");
    if (home == nullptr || !out.assign(home) || !out.append("/Library/Application Support/"))
    {
        return false;
    }
#elif EMBER_PLATFORM_WINDOWS
    const char* app_data = std::getenv("APPDATA");
    if (app_data == nullptr || !out.assign(app_data) || !out.append('/'))
    {
        return false;
    }
#else  // Linux
    const char* xdg = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    if (xdg != nullptr && xdg[0] != '\0')
    {
        if (!out.assign(xdg) || !out.append('/'))
        {
            return false;
        }
    }
    else if (home == nullptr || !out.assign(home) || !out.append("/.local/share/"))
    {
        return false;
    }
#endif // EMBER_PLATFORM_MACOS

    out.append("Ember/");
    for (const char* c = folder; *c != '\0'; ++c)
    {
        const bool portable = (*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') ||
                              *c == ' ' || *c == '-' || *c == '_' || *c == '.';
        out.append(portable ? *c : '_');
    }

    return out.append('/') && !out.truncated();
}

EMBER_COLD_FN bool has_probe(const PathString& root, const char* probe)
{
    PathString candidate{ root.view() };
    return candidate.append(probe) && native_file_exists(candidate.c_str());
}

} // namespace

EMBER_COLD_FN bool native_init()
{
    return true;
}

EMBER_COLD_FN void native_shutdown() {}

EMBER_COLD_FN bool native_find_roots(const Config& config, Roots& out)
{
    out = {};
    PathString& data_root = out.data_root;

    PathString executable;
    PathString working;
    const bool have_executable = executable_folder(executable);
    const bool have_working = working_folder(working);

    if (config.data_probe == nullptr)
    {
        if (!have_executable)
        {
            return false;
        }
        data_root = executable;
    }
    else if (have_executable && has_probe(executable, config.data_probe))
    {
        data_root = executable;
    }
    else if (have_working && has_probe(working, config.data_probe))
    {
        data_root = working;
    }
    else
    {
        fatal_error("No game data found!\n"
                    "Looked for %s in:\n"
                    "  %s\n"
                    "  %s",
                    config.data_probe, have_executable ? executable.c_str() : "(no executable folder)",
                    have_working ? working.c_str() : "(no working folder)");
    }

    if (config.user_root != nullptr && config.user_root[0] != '\0')
    {
        if (out.user_root.assign(config.user_root) &&
            (out.user_root.view().back() == '/' || out.user_root.append('/')) && !out.user_root.truncated())
        {
            out.user = UserRoot::Own;
            return true;
        }
        log::warning(log::Channel::Fs, "--user-root is too long; using the per-user folder");
        out.user_root.clear();
    }

    if (config.user_folder != nullptr)
    {
        if (user_data_folder(config.user_folder, out.user_root))
        {
            out.user = UserRoot::Own;
        }
        else
        {
            log::warning(log::Channel::Fs, "no per-user data folder; user/ is the data root");
            out.user_root.clear();
        }
    }

    return true;
}

bool native_open(const ResolvedPath& path, OpenMode mode, NativeFile& out)
{
    if (path.device == Device::MemoryCard)
    {
        return virtual_card_open(path, mode, out);
    }

    const char* flags = mode == OpenMode::Read ? "rb" : (mode == OpenMode::Truncate ? "wb" : "ab");
    std::FILE* file = std::fopen(path.path.c_str(), flags);
    if (file == nullptr)
    {
        return false;
    }

    out.file = file;
    out.device = path.device;
    return true;
}

bool native_close(NativeFile& file)
{
    if (file.device == Device::MemoryCard)
    {
        return virtual_card_close(file);
    }

    const bool closed = std::fclose(as_file(file)) == 0;
    file.file = nullptr;
    return closed;
}

s64 native_read(NativeFile& file, void* dst, u32 bytes)
{
    const usize got = std::fread(dst, 1, bytes, as_file(file));
    if (got < bytes && std::ferror(as_file(file)) != 0)
    {
        std::clearerr(as_file(file));
        return -1;
    }
    return static_cast<s64>(got);
}

s64 native_write(NativeFile& file, const void* src, u32 bytes)
{
    if (file.device == Device::MemoryCard)
    {
        return virtual_card_write(file, src, bytes);
    }

    const usize wrote = std::fwrite(src, 1, bytes, as_file(file));
    return wrote == bytes ? static_cast<s64>(wrote) : -1;
}

bool native_seek(NativeFile& file, u64 offset)
{
    return seek_to(as_file(file), offset, SEEK_SET);
}

bool native_size(NativeFile& file, u64& out)
{
    if (!seek_to(as_file(file), 0, SEEK_END))
    {
        return false;
    }

    const s64 end = tell(as_file(file));
    if (end < 0)
    {
        return false;
    }

    out = static_cast<u64>(end);
    return true;
}

bool native_flush(NativeFile& file, const ResolvedPath&)
{
    return std::fflush(as_file(file)) == 0;
}

bool native_file_exists(const char* device_path)
{
    PathString card_host;
    const MemoryCardPath card = virtual_card_path(device_path, card_host);
    if (card == MemoryCardPath::Unavailable)
    {
        return false;
    }
    if (card == MemoryCardPath::Mapped)
    {
        device_path = card_host.c_str();
    }

    std::FILE* file = std::fopen(device_path, "rb");
    if (file == nullptr)
    {
        return false;
    }

    std::fclose(file);
    return true;
}

bool native_directory_exists(const char* device_path)
{
    PathString card_host;
    const MemoryCardPath card = virtual_card_path(device_path, card_host);
    if (card == MemoryCardPath::Unavailable)
    {
        return false;
    }
    if (card == MemoryCardPath::Mapped)
    {
        device_path = card_host.c_str();
    }

#if EMBER_PLATFORM_WINDOWS
    struct _stat64 info{};
    return _stat64(device_path, &info) == 0 && (info.st_mode & _S_IFDIR) != 0;
#else  // EMBER_PLATFORM_WINDOWS
    struct stat info{};
    return stat(device_path, &info) == 0 && S_ISDIR(info.st_mode);
#endif // EMBER_PLATFORM_WINDOWS
}

bool native_make_directory(const char* device_path)
{
    PathString card_host;
    if (virtual_card_path(device_path, card_host) != MemoryCardPath::NotCard)
    {
        return virtual_card_make_directory(device_path);
    }

#if EMBER_PLATFORM_WINDOWS
    const bool made = _mkdir(device_path) == 0;
#else  // EMBER_PLATFORM_WINDOWS
    const bool made = mkdir(device_path, 0755) == 0;
#endif // EMBER_PLATFORM_WINDOWS
    return made || (errno == EEXIST && native_directory_exists(device_path));
}

bool native_remove(const char* device_path)
{
    PathString card_host;
    if (virtual_card_path(device_path, card_host) != MemoryCardPath::NotCard)
    {
        return virtual_card_remove(device_path, false);
    }

    return std::remove(device_path) == 0;
}

bool native_remove_directory(const char* device_path)
{
    PathString card_host;
    if (virtual_card_path(device_path, card_host) != MemoryCardPath::NotCard)
    {
        return virtual_card_remove(device_path, true);
    }

#if EMBER_PLATFORM_WINDOWS
    return _rmdir(device_path) == 0;
#else  // EMBER_PLATFORM_WINDOWS
    return rmdir(device_path) == 0;
#endif // EMBER_PLATFORM_WINDOWS
}

} // namespace detail
} // namespace ember::sys::fs
