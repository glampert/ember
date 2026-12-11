// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: file_target.hpp
// Brief: An AppendTarget that appends to a file under user/ (engine/sys/appender.hpp): the log
//        file and the frame log write through it.
//
// - begin() (main) resolves the path once and truncates the file. Every flush then opens, appends
//   and closes on the BackgroundWriter's thread, through the ResolvedPath: only close puts data on
//   a FAT drive (iop.md), and the resolved path stays usable after fs::shutdown.
// - write_now() is the same write on the calling thread, for the log file's Direct mode.
// ================================================================================================
#pragma once

#include "ember/engine/sys/appender.hpp"
#include "ember/engine/sys/fs.hpp"

namespace ember::sys::fs
{

class FileTarget final : public AppendTarget
{
public:
    // Main: an engine path under user/. False when it does not resolve.
    bool set_path(const char* path);
    const ResolvedPath& resolved() const { return m_resolved; }

    bool begin() override; // truncates (and makes the parent folders)
    bool write(std::span<const u8> bytes) override;

    // An append on the calling thread, when no appender owns the target.
    bool write_now(std::span<const u8> bytes) { return write(bytes); }

private:
    ResolvedPath m_resolved;
    bool m_resolved_ok = false;
};

} // namespace ember::sys::fs
