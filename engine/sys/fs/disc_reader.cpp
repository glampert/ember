// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: disc_reader.cpp
// Brief: The ISO9660 index and the disc's file reads (disc_reader.hpp).
//
// Derived from quake2-ps2: src/ps2/fs/cdvd_device.cpp (FindRoot, BuildIndex, ReadExtent). The
// index is built depth-first with a fixed stack, in two passes (measure, then fill), so its
// entries, path pool and HashMap are sized exactly once and freed at unmount; quake2 grew its
// arrays and kept them.
//
// ISO9660 facts it relies on (ECMA-119):
//   - Volume descriptors start at sector 16: type, "CD001", version. Type 1 is the primary
//     descriptor, whose root directory record sits at byte 156; type 255 ends the set.
//   - A directory record: length (byte 0), extent LBA (LE at 2), data length (LE at 10), flags
//     (25: 0x02 directory, 0x80 more extents follow), name length (32), name (33). Records never
//     cross a sector; a zero length pads the rest of one. Names "\0" and "\1" are "." and "..".
//   - File names end in ";version", and a name without an extension keeps its '.' ("NAME.;1").
// ================================================================================================

#include "ember/engine/sys/fs/disc_reader.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/sys/fs.hpp"

#include <cstring>

namespace ember::sys::fs::detail
{
namespace
{

constexpr u32 kFirstVolumeDescriptor = 16;
constexpr u32 kMaxVolumeDescriptors = 32;
constexpr u8 kPrimaryDescriptor = 1;
constexpr u8 kTerminatorDescriptor = 255;
constexpr u32 kRootRecordOffset = 156;

constexpr u32 kRecordMinBytes = 34;
constexpr u8 kFlagDirectory = 0x02;
constexpr u8 kFlagMultiExtent = 0x80;

constexpr u32 kMaxDirectSectors = 128; // one source call: 256 KiB

u32 read_le32(const u8* bytes)
{
    return static_cast<u32>(bytes[0]) | (static_cast<u32>(bytes[1]) << 8) | (static_cast<u32>(bytes[2]) << 16) |
           (static_cast<u32>(bytes[3]) << 24);
}

char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// "/Dir\\Sub/FILE.BIN;1" -> "dir/sub/file.bin". False when it does not fit.
bool normalize(std::string_view path, char* out, u32 capacity, u32& length)
{
    length = 0;
    usize i = 0;
    while (i < path.size())
    {
        const char c = path[i];
        if (c == '/' || c == '\\')
        {
            if (length > 0 && out[length - 1] != '/')
            {
                if (length + 1 > capacity)
                {
                    return false;
                }
                out[length++] = '/';
            }
            ++i;
        }
        else if (c == ';')
        {
            while (i < path.size() && path[i] != '/' && path[i] != '\\')
            {
                ++i; // the version, up to the next separator
            }
        }
        else
        {
            if (length + 1 > capacity)
            {
                return false;
            }
            out[length++] = lower(c);
            ++i;
        }
    }

    if (length > 0 && out[length - 1] == '/')
    {
        --length;
    }
    return true;
}

bool is_aligned_64(const void* pointer)
{
    return (reinterpret_cast<usize>(pointer) & 63u) == 0;
}

} // namespace

struct DiscReader::Walk
{
    struct Level
    {
        u32 lba;
        u32 bytes;
        u32 offset;      // the next record's byte offset in the extent
        u32 path_length; // the folder's path length in `path`
    };

    bool fill = false; // false: count only
    u32 entries = 0;
    u32 path_bytes = 0;
    u32 directories = 0;
    u32 loaded_lba = ~0u; // the directory sector in the bounce buffer
    Level levels[kDiscMaxDepth + 1];
    u32 depth = 0;
    char path[kMaxPathChars + 1];
};

bool DiscReader::read_sectors(u32 lba, u32 count, void* dst)
{
    EMBER_ASSERT(is_aligned_64(dst));
    ++m_stats.reads;
    m_stats.sectors += count;
    if (!m_source.read(m_source.context, lba, count, dst))
    {
        ++m_stats.failures;
        return false;
    }
    return true;
}

bool DiscReader::walk(Walk& state, const char** failure)
{
    // The root's record, from the primary volume descriptor (read into the bounce buffer).
    const u8* const sector = m_bounce;
    u32 root_lba = 0;
    u32 root_bytes = 0;
    bool found = false;

    for (u32 i = 0; i < kMaxVolumeDescriptors && !found; ++i)
    {
        if (!read_sectors(kFirstVolumeDescriptor + i, 1, m_bounce))
        {
            *failure = "the disc's volume descriptors did not read";
            return false;
        }
        if (std::memcmp(sector + 1, "CD001", 5) != 0)
        {
            *failure = "the disc is not ISO9660";
            return false;
        }
        if (sector[0] == kTerminatorDescriptor)
        {
            break;
        }
        if (sector[0] == kPrimaryDescriptor)
        {
            root_lba = read_le32(sector + kRootRecordOffset + 2);
            root_bytes = read_le32(sector + kRootRecordOffset + 10);
            found = true;
        }
    }

    if (!found)
    {
        *failure = "the disc has no primary volume descriptor";
        return false;
    }

    const auto add = [&](const char* path, u32 path_length, u32 lba, u32 bytes, bool is_directory)
    {
        if (state.fill)
        {
            m_entries[state.entries] = { lba, bytes, is_directory };

            // The key views the pool, which outlives the map. The first of two names that differ
            // only in case wins.
            char* const pooled = m_paths + state.path_bytes;
            std::memcpy(pooled, path, path_length);
            const std::string_view key{ pooled, path_length };
            if (!m_lookup.contains(key))
            {
                m_lookup.insert(key, state.entries);
            }
        }
        ++state.entries;
        state.path_bytes += path_length;
        state.directories += is_directory ? 1u : 0u;
    };

    add("", 0, root_lba, root_bytes, true);
    state.levels[0] = { root_lba, root_bytes, 0, 0 };
    state.depth = 1;
    state.loaded_lba = ~0u;

    while (state.depth > 0)
    {
        Walk::Level& level = state.levels[state.depth - 1];
        if (level.offset >= level.bytes)
        {
            --state.depth;
            continue;
        }

        const u32 sector_index = level.offset / kDiscSectorBytes;
        const u32 in_sector = level.offset % kDiscSectorBytes;
        const u32 sector_bytes = level.bytes - sector_index * kDiscSectorBytes < kDiscSectorBytes
                                     ? level.bytes - sector_index * kDiscSectorBytes
                                     : kDiscSectorBytes;
        const u32 lba = level.lba + sector_index;
        if (state.loaded_lba != lba)
        {
            if (!read_sectors(lba, 1, m_bounce))
            {
                *failure = "a directory of the disc did not read";
                return false;
            }
            state.loaded_lba = lba;
        }

        const u8* const record = sector + in_sector;
        const u32 record_bytes = in_sector < sector_bytes ? record[0] : 0u;
        if (record_bytes == 0)
        {
            level.offset = (sector_index + 1) * kDiscSectorBytes; // padding to the sector's end
            continue;
        }

        const u32 name_bytes = record[32];
        if (record_bytes < kRecordMinBytes || in_sector + record_bytes > sector_bytes ||
            33u + name_bytes > record_bytes)
        {
            *failure = "a directory of the disc is damaged";
            return false;
        }
        level.offset += record_bytes;

        const char* name = reinterpret_cast<const char*>(record + 33);
        if (name_bytes == 1 && (name[0] == '\0' || name[0] == '\1'))
        {
            continue; // "." and ".."
        }

        const u8 flags = record[25];
        if ((flags & kFlagMultiExtent) != 0)
        {
            *failure = "a file on the disc is in more than one extent (over 4 GiB)";
            return false;
        }

        // "NAME.EXT;1" -> "name.ext"; "NAME.;1" -> "name".
        u32 length = 0;
        while (length < name_bytes && name[length] != ';')
        {
            ++length;
        }
        if (length > 0 && name[length - 1] == '.')
        {
            --length;
        }
        if (length == 0)
        {
            *failure = "a directory of the disc is damaged";
            return false;
        }

        const u32 parent_length = level.path_length;
        const u32 path_length = parent_length + (parent_length > 0 ? 1u : 0u) + length;
        if (path_length > kMaxPathChars)
        {
            *failure = "a path on the disc is longer than 255 characters";
            return false;
        }

        char* at = state.path + parent_length;
        if (parent_length > 0)
        {
            *at++ = '/';
        }
        for (u32 i = 0; i < length; ++i)
        {
            at[i] = lower(name[i]);
        }

        const bool is_directory = (flags & kFlagDirectory) != 0;
        add(state.path, path_length, read_le32(record + 2), read_le32(record + 10), is_directory);

        if (is_directory)
        {
            if (state.depth > kDiscMaxDepth)
            {
                *failure = "the disc's folders are nested deeper than 8 levels";
                return false;
            }
            state.levels[state.depth++] = { read_le32(record + 2), read_le32(record + 10), 0, path_length };
        }
    }

    return true;
}

EMBER_COLD_FN bool DiscReader::mount(const SectorSource& source, const char** failure)
{
    EMBER_VERIFY_MSG(!mounted(), "DiscReader mounted twice");
    EMBER_ASSERT(source.read != nullptr && failure != nullptr);

    m_source = source;
    m_stats = {};
    m_bounce =
        static_cast<u8*>(mem::alloc(kDiscCacheSectors * kDiscSectorBytes, mem::Tag::Fs, mem::Alignment::Align64));
    m_bounce_count = 0;

    // Pass 1 measures; pass 2 fills what it sized.
    Walk measure;
    if (!walk(measure, failure))
    {
        unmount();
        return false;
    }

    // Entries, then the path pool; the map sizes itself for the entry count. Out of memory fails
    // the mount: a game can say so rather than stop.
    const u32 entries = measure.entries;
    const u32 path_bytes = measure.path_bytes;
    const usize entry_bytes = entries * sizeof(Entry);
    m_index = mem::try_alloc(entry_bytes + path_bytes, mem::Tag::Fs);
    if (m_index == nullptr || !m_lookup.init(entries, mem::Tag::Fs))
    {
        *failure = "out of memory for the disc's index";
        unmount();
        return false;
    }
    m_entries = static_cast<Entry*>(m_index);
    m_paths = static_cast<char*>(m_index) + entry_bytes;

    Walk second;
    second.fill = true;
    if (!walk(second, failure))
    {
        unmount();
        return false;
    }
    if (second.entries != entries || second.path_bytes != path_bytes)
    {
        *failure = "the disc changed while it was indexed";
        unmount();
        return false;
    }

    if (!m_lock.init("disc"))
    {
        *failure = "the disc's lock did not start";
        unmount();
        return false;
    }

    m_stats = {};
    m_stats.files = entries - second.directories;
    m_stats.directories = second.directories;
    m_stats.index_bytes = static_cast<u32>(
        entry_bytes + path_bytes + m_lookup.slot_count() * (sizeof(u32) + sizeof(std::string_view) + sizeof(u32)));
    m_bounce_count = 0;
    return true;
}

EMBER_COLD_FN void DiscReader::unmount()
{
    if (m_lock.valid())
    {
        m_lock.shutdown();
    }

    m_lookup.shutdown();
    mem::free(m_index);
    mem::free(m_bounce);
    m_index = nullptr;
    m_bounce = nullptr;
    m_entries = nullptr;
    m_paths = nullptr;
    m_bounce_count = 0;

    for (File& file : m_files)
    {
        file = {};
    }
}

const DiscReader::Entry* DiscReader::lookup(std::string_view normalized) const
{
    const u32* index = m_lookup.find(normalized); // null before the mount: the map is empty
    return index != nullptr ? &m_entries[*index] : nullptr;
}

bool DiscReader::find(std::string_view path, DiscEntry& out) const
{
    char normalized[kMaxPathChars + 1];
    u32 length = 0;
    const Entry* entry =
        mounted() && normalize(path, normalized, kMaxPathChars, length) ? lookup({ normalized, length }) : nullptr;
    if (entry == nullptr)
    {
        return false;
    }

    out = { entry->lba, entry->bytes, entry->is_directory };
    return true;
}

s32 DiscReader::open(std::string_view path)
{
    DiscEntry entry;
    if (!find(path, entry) || entry.is_directory)
    {
        return -1;
    }

    ScopedLock lock{ m_lock };
    for (u32 i = 0; i < kDiscMaxOpenFiles; ++i)
    {
        if (!m_files[i].open)
        {
            m_files[i] = { entry.lba, entry.bytes, 0, true };
            return static_cast<s32>(i);
        }
    }
    return -1;
}

bool DiscReader::valid_file(s32 file) const
{
    return file >= 0 && static_cast<u32>(file) < kDiscMaxOpenFiles && m_files[file].open;
}

void DiscReader::close(s32 file)
{
    if (valid_file(file))
    {
        ScopedLock lock{ m_lock };
        m_files[file] = {};
    }
}

bool DiscReader::seek(s32 file, u64 offset)
{
    if (!valid_file(file) || offset > m_files[file].bytes)
    {
        return false;
    }

    m_files[file].position = offset;
    return true;
}

u64 DiscReader::size(s32 file) const
{
    return valid_file(file) ? m_files[file].bytes : 0;
}

s64 DiscReader::read(s32 file, void* dst, u32 bytes)
{
    if (!valid_file(file))
    {
        return -1;
    }

    ScopedLock lock{ m_lock };
    File& f = m_files[file];
    const u64 available = f.bytes - f.position;
    u32 left = bytes < available ? bytes : static_cast<u32>(available);
    u8* to = static_cast<u8*>(dst);
    u32 done = 0;

    while (left > 0)
    {
        const u32 lba = f.lba + static_cast<u32>(f.position / kDiscSectorBytes);
        const u32 in_sector = static_cast<u32>(f.position % kDiscSectorBytes);

        // Whole sectors into an aligned destination go straight there.
        if (in_sector == 0 && left >= kDiscSectorBytes && is_aligned_64(to))
        {
            u32 count = left / kDiscSectorBytes;
            count = count < kMaxDirectSectors ? count : kMaxDirectSectors;
            if (!read_sectors(lba, count, to))
            {
                return -1;
            }

            const u32 moved = count * kDiscSectorBytes;
            to += moved;
            done += moved;
            left -= moved;
            f.position += moved;
            continue;
        }

        // Anything else through the bounce buffer. A miss fills all of it, up to the file's end,
        // and it keeps that run: small sequential reads cost one drive read per 32 KiB (quake2
        // read only the request's sectors).
        if (m_bounce_count == 0 || lba < m_bounce_lba || lba >= m_bounce_lba + m_bounce_count)
        {
            const u32 file_sectors = (f.bytes + kDiscSectorBytes - 1) / kDiscSectorBytes;
            const u32 sectors_left = file_sectors - static_cast<u32>(f.position / kDiscSectorBytes);
            const u32 count = sectors_left < kDiscCacheSectors ? sectors_left : kDiscCacheSectors;

            m_bounce_count = 0;
            if (!read_sectors(lba, count, m_bounce))
            {
                return -1;
            }
            m_bounce_lba = lba;
            m_bounce_count = count;
        }

        const u32 from = (lba - m_bounce_lba) * kDiscSectorBytes + in_sector;
        const u32 held = m_bounce_count * kDiscSectorBytes - from;
        const u32 moved = left < held ? left : held;
        std::memcpy(to, m_bounce + from, moved);
        to += moved;
        done += moved;
        left -= moved;
        f.position += moved;
    }

    return done;
}

} // namespace ember::sys::fs::detail
