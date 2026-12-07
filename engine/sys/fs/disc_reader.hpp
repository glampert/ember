// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: disc_reader.hpp
// Brief: fs's disc device minus the drive (system.md §3.1): an ISO9660 index and file reads over a
//        sector source. The PS2 feeds it sceCdRead (engine/ps2/sys/fs/cdvd.cpp); the unit tests
//        feed it an image in memory, so all of it runs under ASan on a PC. Only engine/sys/fs/
//        and engine/ps2/sys/fs/ include this header.
//
// Paths are relative to the disc's root ("dir/file.bin"), matched without regard to case, with or
// without the ";1" version; '\' separates like '/'. The index is built once at mount from the
// primary volume descriptor (no Joliet or Rock Ridge) and does not change after it.
//
// Threads: mount, unmount, open and close on the main thread; read from the main thread and from
// AsyncReader's loader, serialized by the reader's own mutex; seek and size by a file's owner.
// Nothing after mount logs or allocates.
// ================================================================================================
#pragma once

#include "ember/engine/containers/hash_map.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/types.hpp"

#include <string_view>

namespace ember::sys::fs::detail
{

constexpr u32 kDiscSectorBytes = 2048;
constexpr u32 kDiscMaxOpenFiles = 32;
constexpr u32 kDiscMaxDepth = 8;      // folders below the root, as ISO9660 allows
constexpr u32 kDiscCacheSectors = 16; // the bounce buffer: 32 KiB, one AsyncReader chunk

// Reads `count` whole sectors starting at `lba` into `dst`, which is 64-byte aligned and
// count * kDiscSectorBytes long. False on a drive error.
struct SectorSource
{
    bool (*read)(void* context, u32 lba, u32 count, void* dst) = nullptr;
    void* context = nullptr;
};

struct DiscEntry
{
    u32 lba = 0;
    u32 bytes = 0;
    bool is_directory = false;
};

struct DiscStats
{
    u32 files = 0;
    u32 directories = 0; // the root included
    u32 index_bytes = 0;
    u32 reads = 0;   // source calls after the mount
    u32 sectors = 0; // sectors they read
    u32 failures = 0;
};

class DiscReader final
{
public:
    DiscReader() = default;

    DiscReader(const DiscReader&) = delete;
    DiscReader& operator=(const DiscReader&) = delete;

    // Reads the volume descriptors and indexes every file and folder (mem::Tag::Fs: the entries
    // and path pool in one block, a HashMap from path to entry). On failure, out of memory
    // included, *failure says why ("a directory of the disc is damaged") and nothing stays
    // allocated.
    bool mount(const SectorSource& source, const char** failure);
    void unmount(); // frees the index; files left open are closed
    bool mounted() const { return m_index != nullptr; }

    bool find(std::string_view path, DiscEntry& out) const;

    // A file slot, or -1: missing, a folder, or all kDiscMaxOpenFiles in use.
    s32 open(std::string_view path);
    void close(s32 file);

    // Bytes read from the file's position (fewer at its end), or -1 on a drive error.
    s64 read(s32 file, void* dst, u32 bytes);
    bool seek(s32 file, u64 offset); // false past the end
    u64 size(s32 file) const;

    DiscStats stats() const { return m_stats; }

private:
    struct Entry
    {
        u32 lba;
        u32 bytes;
        bool is_directory;
    };

    struct File
    {
        u32 lba = 0;
        u32 bytes = 0;
        u64 position = 0;
        bool open = false;
    };

    struct Walk; // the index build's state (disc_reader.cpp)

    bool walk(Walk& walk, const char** failure);
    bool read_sectors(u32 lba, u32 count, void* dst);
    const Entry* lookup(std::string_view normalized) const;
    bool valid_file(s32 file) const;

    SectorSource m_source;
    Mutex m_lock;

    // One allocation holds the entries and the path pool (lower case, '/'-separated, no version);
    // the map's keys are views into the pool, its values entry indices.
    void* m_index = nullptr;
    Entry* m_entries = nullptr;
    char* m_paths = nullptr;
    HashMap<std::string_view, u32> m_lookup;

    u8* m_bounce = nullptr; // kDiscCacheSectors sectors, 64-byte aligned
    u32 m_bounce_lba = 0;
    u32 m_bounce_count = 0; // 0: holds nothing

    File m_files[kDiscMaxOpenFiles];
    DiscStats m_stats;
};

} // namespace ember::sys::fs::detail
