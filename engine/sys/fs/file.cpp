// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: file.cpp
// Brief: ReadFile and WriteFile (engine/sys/fs.hpp) over the per-platform native layer.
// ================================================================================================

#include "ember/engine/sys/fs.hpp"

#include "ember/engine/sys/fs/native.hpp"

#include <string_view>

namespace ember::sys::fs
{
namespace
{

bool is_separator(char c)
{
    return c == '/' || c == '\\';
}

// Every folder between the mount's root and the file: "user/a/b/x.txt" makes user/a and user/a/b.
// With include_root, the root's own folders too (a PC per-user folder made on its first write);
// a separator right after a device or drive ("mass0:/", "C:\") names no folder.
bool make_parent_folders(const ResolvedPath& resolved, bool include_root)
{
    PathString folder;
    const std::string_view path = resolved.path.view();

    for (usize i = include_root ? 1 : resolved.root_length; i < path.size(); ++i)
    {
        if (!is_separator(path[i]) || path[i - 1] == ':' || is_separator(path[i - 1]))
        {
            continue;
        }

        folder.assign(path.substr(0, i));
        if (!detail::native_directory_exists(folder.c_str()) && !detail::native_make_directory(folder.c_str()))
        {
            return false;
        }
    }

    return true;
}

} // namespace

// ------------------------------------------------------------------------------------------------
// ReadFile

bool ReadFile::open(const char* path)
{
    close();

    ResolvedPath resolved;
    if (!resolve(path, resolved) || !detail::native_open(resolved, detail::OpenMode::Read, m_file))
    {
        return false;
    }

    if (!detail::native_size(m_file, m_size) || !detail::native_seek(m_file, 0))
    {
        close();
        return false;
    }

    m_position = 0;
    return true;
}

u32 ReadFile::read(void* dst, u32 bytes)
{
    if (!is_open() || bytes == 0)
    {
        return 0;
    }

    const s64 got = detail::native_read(m_file, dst, bytes);
    if (got <= 0)
    {
        return 0;
    }

    m_position += static_cast<u64>(got);
    return static_cast<u32>(got);
}

bool ReadFile::seek(u64 offset)
{
    if (!is_open() || offset > m_size || !detail::native_seek(m_file, offset))
    {
        return false;
    }

    m_position = offset;
    return true;
}

void ReadFile::close()
{
    if (is_open())
    {
        detail::native_close(m_file);
    }

    m_file = {};
    m_size = 0;
    m_position = 0;
}

// ------------------------------------------------------------------------------------------------
// WriteFile

bool WriteFile::open(const char* path, WriteMode mode)
{
    ResolvedPath resolved;
    return resolve(path, resolved) && open(resolved, mode);
}

bool WriteFile::open(const ResolvedPath& path, WriteMode mode)
{
    close();
    m_path = path;

    // The root's folders are checked only when the cheap attempt fails: the log file opens once a
    // line, and every check is an IOP call on the PS2.
    const detail::OpenMode open_mode =
        mode == WriteMode::Append ? detail::OpenMode::Append : detail::OpenMode::Truncate;
    if (!make_parent_folders(m_path, false) || !detail::native_open(m_path, open_mode, m_file))
    {
        if (!make_parent_folders(m_path, true) || !detail::native_open(m_path, open_mode, m_file))
        {
            return false;
        }
    }

    m_failed = false;
    return true;
}

u32 WriteFile::write(const void* src, u32 bytes)
{
    if (!is_open() || m_failed)
    {
        return 0;
    }

    if (bytes == 0)
    {
        return 0;
    }

    const s64 wrote = detail::native_write(m_file, src, bytes);
    if (wrote != static_cast<s64>(bytes))
    {
        m_failed = true;
        return wrote > 0 ? static_cast<u32>(wrote) : 0;
    }

    return bytes;
}

bool WriteFile::flush()
{
    if (!is_open() || m_failed)
    {
        return false;
    }

    if (!detail::native_flush(m_file, m_path))
    {
        m_failed = true;
        return false;
    }

    return true;
}

bool WriteFile::close()
{
    if (!is_open())
    {
        return false;
    }

    const bool closed = detail::native_close(m_file);
    const bool ok = closed && !m_failed;

    m_file = {};
    m_failed = false;
    return ok;
}

} // namespace ember::sys::fs
