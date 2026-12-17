// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: fs.hpp
// Brief: File IO (system.md §3, D-47): mounts from engine paths to devices, the data root, and
//        ReadFile/WriteFile. The background loader is engine/sys/fs/async_reader.hpp.
//
// Engine paths are device-independent: "<mount prefix><relative path>", '/'-separated, every
// component non-empty and printable, without ".", "..", ':' or '\' ("data/levels/graybox.epk").
// init() mounts two prefixes:
//   data/  the data root: where Config::data_probe was found (system.md §3.2), else the
//          executable's folder on the boot device;
//   user/  the writable root: the data root on the PS2; on PC a per-user folder named
//          Config::user_folder, or the data root when that is null.
// Games may mount more (mount()); start_memory_cards() mounts mc0/ and mc1/ (fs/memory_card.hpp).
//
// One declaration, one definition per platform: engine/ps2/sys/fs/ (fileXio, every boot profile)
// and engine/pc/sys/fs/ (std::FILE); the shared code is in engine/sys/fs/. Main thread only,
// except for what AsyncReader's loader does through the native layer.
// ================================================================================================
#pragma once

#include "ember/engine/containers/fixed_string.hpp"
#include "ember/engine/types.hpp"

namespace ember::sys::fs
{

constexpr u32 kMaxPathChars = 255;       // a device path: root + relative path
constexpr u32 kMaxMountPrefixChars = 31; // "data/", "user/", "data/movies/"
constexpr u32 kMaxMounts = 8;

using PathString = FixedString<kMaxPathChars + 1>;

enum class Device : u8
{
    Host,       // PS2: host: (PCSX2's HostFs, ps2link). PC: every directory.
    Usb,        // massN: (BDM + FatFs): data persists only on close.
    Hdd,        // pfs0: (APA/PFS): metadata persists on flush (fileXioSync).
    Disc,       // cdrom0: (the PS2's own ISO9660 reader over sceCdRead): read-only.
    MemoryCard, // mc0:, mc1: (libmc): MCMAN commits a file on close; three open files at most.
    Count,
};

const char* device_name(Device device);

enum class Priority : u8
{
    Critical,
    High,
    Normal,
    Low,
};

enum class WriteMode : u8
{
    Truncate,
    Append,
};

struct Config
{
    // An engine-relative path under data/ ("game.epk"): the file whose folder is the data root.
    // Null: the executable's folder on the boot device, if it opens.
    const char* data_probe = nullptr;

    // PC only: user/ is <per-user data folder>/Ember/<user_folder>/ (characters other than
    // letters, digits, ' ', '-', '_' and '.' become '_'). Null: user/ is data/.
    const char* user_folder = nullptr;

    // PC only: a folder (a native path) to be user/ instead, made on the first write
    // (`--user-root`, which ember-run passes to keep a run's output in its run folder). The PS2
    // ignores it: there user/ is the data root's writable device.
    const char* user_root = nullptr;
};

// After sys::boot, before Game::init (it may start embedded IOP modules). Mounts data/ and user/.
// False when the data root was not found without a probe (data/ and user/ stay unmounted); a probe
// that is found nowhere is fatal, naming everywhere it looked.
bool init(const Config& config);
void shutdown();
bool initialized();

// A device path's mount: what an engine path resolves to.
struct ResolvedPath
{
    Device device = Device::Host;
    u16 root_length = 0; // the leading characters of path that are the mount's device root
    PathString path;
};

// prefix: one or more components, each followed by '/' ("data/"). device_root: a device path
// ending in ':' or a separator ("host:", "mass0:/APPS/GAME/", "pfs0:/"). Replaces an existing
// mount of the same prefix. False when the prefix or the root is malformed, or the table is full.
bool mount(const char* prefix, Device device, const char* device_root);
bool unmount(const char* prefix);

// The mount with the longest prefix that starts the path. False for a malformed path, no mount,
// or a device path over kMaxPathChars.
bool resolve(const char* path, ResolvedPath& out);
bool is_valid_path(const char* path);

bool exists(const char* path);           // a file that opens for reading
bool remove(const char* path);           // a file
bool remove_directory(const char* path); // an empty folder

// The same on a path resolve() gave earlier, for threads other than main (save storage's): the
// mount table is the main thread's.
bool exists(const ResolvedPath& path);
bool remove(const ResolvedPath& path);
bool directory_exists(const ResolvedPath& path);
bool make_directory(const ResolvedPath& path); // true when it exists afterwards

// The log file (core.md §2): a log sink that buffers lines (16 KiB) until init() mounts user/,
// then writes them to user/<file_name> ("ember.log" when null) through an Appender, whose
// BackgroundWriter flushes them off the main thread; after shutdown() each line is appended
// directly. The first failure turns it off. Call before sys::boot so the boot lines reach the
// file. Without EMBER_ENABLE_LOG (Release) these do nothing and no file is created.
void begin_log_file(const char* file_name);
void end_log_file();
bool log_file_active(); // registered and not turned off

namespace detail
{

struct NativeFile
{
#if EMBER_PLATFORM_PS2
    s32 fd = -1;
#else  // EMBER_PLATFORM_PS2
    void* file = nullptr; // std::FILE*
#endif // EMBER_PLATFORM_PS2
    Device device = Device::Host;

    bool valid() const;
};

// Tests only: a write that fails part way, as a card pulled or a console switched off mid-save.
// Armed, WriteFile writes bytes_before_fault more bytes to files on `device` (Device::Count: any),
// then writes only the prefix that fits and fails, leaving a partial file. Sticky: from then on,
// opening a file for writing, removing a file and making a folder fail too (the card is gone),
// until cleared; otherwise the fault is spent once it trips. Set it only while nothing is writing.
struct WriteFault
{
    u32 bytes_before_fault = 0;
    bool sticky = false;
    Device device = Device::Count;
};

void set_write_fault(const WriteFault* fault); // null clears it
bool write_fault_tripped();

} // namespace detail

// Sequential reads with seeking: configs, small files, anything read once on the main thread.
// Streaming goes through AsyncReader.
class ReadFile final
{
public:
    ReadFile() = default;
    ~ReadFile() { close(); }

    ReadFile(const ReadFile&) = delete;
    ReadFile& operator=(const ReadFile&) = delete;

    bool open(const char* path);
    bool open(const ResolvedPath& path); // a path resolved earlier (another thread's)
    bool is_open() const { return m_file.valid(); }

    // Bytes read: fewer than asked at the end of the file or on an error.
    u32 read(void* dst, u32 bytes);
    bool seek(u64 offset); // false past the end
    u64 size() const { return m_size; }
    u64 position() const { return m_position; }

    void close();

private:
    detail::NativeFile m_file;
    u64 m_size = 0;
    u64 m_position = 0;
};

// Writes, creating missing parent folders: logs, captures, saves (never the disc).
class WriteFile final
{
public:
    WriteFile() = default;
    ~WriteFile() { close(); }

    WriteFile(const WriteFile&) = delete;
    WriteFile& operator=(const WriteFile&) = delete;

    bool open(const char* path, WriteMode mode);

    // A path resolve() gave earlier: it stays usable after its mount goes (the log file writes
    // its last lines after fs::shutdown).
    bool open(const ResolvedPath& path, WriteMode mode);

    bool is_open() const { return m_file.valid(); }

    // Bytes written: fewer than asked on an error, after which every write fails.
    u32 write(const void* src, u32 bytes);

    // Makes what was written so far survive power loss: fileXioSync on PFS, a close and reopen on
    // FAT (where only close persists data), fflush on PC.
    bool flush();

    // False when the file may not hold everything written (an earlier write or the close failed).
    bool close();

private:
    detail::NativeFile m_file;
    ResolvedPath m_path;
    bool m_failed = false;
};

} // namespace ember::sys::fs
