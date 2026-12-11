// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: native.hpp
// Brief: The per-platform half of fs (engine/sys/fs.hpp): device-path file calls and the search
//        for the data root. engine/ps2/sys/fs/ implements it with fileXio, engine/pc/sys/fs/ with
//        std::FILE. Only engine/sys/fs/ includes this header.
//
// None of these functions logs or allocates, except native_init and native_find_roots (main
// thread, during fs::init): AsyncReader's loader thread calls the read, seek and size functions.
// ================================================================================================
#pragma once

#include "ember/engine/sys/fs.hpp"

namespace ember::sys::fs::detail
{

enum class OpenMode : u8
{
    Read,
    Truncate, // write, created or emptied
    Append,   // write, created or kept, positioned at the end
};

// PS2: starts fileXio when the boot profile did not (HostFs). Once per run.
bool native_init();

// fs::shutdown: frees what native_find_roots set up (the PS2's disc index).
void native_shutdown();

// Where user/ goes (system.md §3.2).
enum class UserRoot : u8
{
    SameAsData, // the data root (the PS2's drives and host:, the PC test runner)
    Own,        // user_device/user_root (PC's per-user folder)
    None,       // not mounted: a read-only data root (the disc)
};

struct Roots
{
    Device data_device = Device::Host;
    PathString data_root;
    UserRoot user = UserRoot::SameAsData;
    Device user_device = Device::Host; // UserRoot::Own only
    PathString user_root;              // UserRoot::Own only
};

// Finds the data root and the writable root (fs.hpp, system.md §3.2). False when there is no data
// root (no probe, nothing found); a probe found nowhere is fatal.
bool native_find_roots(const Config& config, Roots& out);

bool native_open(const ResolvedPath& path, OpenMode mode, NativeFile& out);
bool native_close(NativeFile& file); // false when the data may not have persisted

// Bytes moved, or a negative error.
s64 native_read(NativeFile& file, void* dst, u32 bytes);
s64 native_write(NativeFile& file, const void* src, u32 bytes);

bool native_seek(NativeFile& file, u64 offset);
bool native_size(NativeFile& file, u64& out); // leaves the position at the end
bool native_flush(NativeFile& file, const ResolvedPath& path);

bool native_file_exists(const char* device_path);
bool native_directory_exists(const char* device_path);
bool native_make_directory(const char* device_path); // true when it exists afterwards
bool native_remove(const char* device_path);
bool native_remove_directory(const char* device_path);

// Shared, not native (file.cpp): the test write fault (fs.hpp) blocks writes to this device now.
bool write_fault_blocks(Device device);

// Shared, not native (log_file.cpp): fs::init settles the log file once it knows where user/ is.
// attach_log_file() writes the buffered lines to user/'s file and goes live;
// log_file_unavailable() turns it off with one warning, leaving stdout as the only log.
// detach_log_file() (fs::shutdown) drains and stops the log file's appender; later lines are
// appended one by one, so the run's last lines still reach the file.
void attach_log_file();
void detach_log_file();
void log_file_unavailable(const char* reason);

} // namespace ember::sys::fs::detail
