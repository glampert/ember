// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: file_target.cpp
// Brief: FileTarget (file_target.hpp): one open, write and close per flush.
// ================================================================================================

#include "ember/engine/sys/fs/file_target.hpp"

namespace ember::sys::fs
{

bool FileTarget::set_path(const char* path)
{
    m_resolved_ok = resolve(path, m_resolved);
    return m_resolved_ok;
}

bool FileTarget::begin()
{
    if (!m_resolved_ok)
    {
        return false;
    }

    WriteFile file;
    if (!file.open(m_resolved, WriteMode::Truncate))
    {
        return false;
    }
    return file.close();
}

bool FileTarget::write(std::span<const u8> bytes)
{
    if (!m_resolved_ok)
    {
        return false;
    }

    WriteFile file;
    if (!file.open(m_resolved, WriteMode::Append))
    {
        return false;
    }

    const u32 size = static_cast<u32>(bytes.size());
    const bool wrote = file.write(bytes.data(), size) == size;
    return file.close() && wrote;
}

} // namespace ember::sys::fs
