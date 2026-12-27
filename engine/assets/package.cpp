// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: package.cpp
// Brief: Mounted packages (package.hpp).
// ================================================================================================

#include "ember/engine/assets/package.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/assets/file_header.hpp"
#include "ember/engine/log.hpp"

#include <algorithm>
#include <cstring>

namespace ember::assets
{

namespace
{

constexpr usize kHeaderBytes = sizeof(PackageHeader);
constexpr usize kEntryBytes = sizeof(PackageEntry);

u64 sectors_for(u64 bytes)
{
    return (bytes + kSectorBytes - 1) / kSectorBytes;
}

bool check_entry(const PackageEntry& entry, const PackageHeader& header, u64 file_bytes, const char* what)
{
    const char* problem = nullptr;
    const u64 start = static_cast<u64>(entry.offset_sectors) * kSectorBytes;

    if (entry.stored_bytes == 0 || entry.bytes == 0)
    {
        problem = "is empty";
    }
    else if (static_cast<u32>(entry.asset_type) >= kAssetTypeCount)
    {
        problem = "has no such asset type";
    }
    else if (entry.compression != Compression::None && entry.compression != Compression::Deflate)
    {
        problem = "has no such compression";
    }
    else if (entry.compression == Compression::None && entry.stored_bytes != entry.bytes)
    {
        problem = "is stored raw, but its sizes differ";
    }
    else if (entry.reserved != 0)
    {
        problem = "has reserved bits set";
    }
    else if (entry.offset_sectors < header.data_sector)
    {
        problem = "starts before the data";
    }
    else if (start + entry.stored_bytes > file_bytes)
    {
        problem = "runs past the end of the file";
    }

    if (problem != nullptr)
    {
        log::error(log::Channel::Assets, "%s: entry %016llx %s", what, entry.id.value, problem);
        return false;
    }

    return true;
}

} // namespace

bool check_package(std::span<const u8> bytes, u64 file_bytes, const char* what)
{
    FileHeader file;
    const HeaderCheck check = check_header(bytes, kPackageMagic, kPackageVersion, true, file);

    if (check != HeaderCheck::Ok)
    {
        char message[192];
        log::error(log::Channel::Assets, "%s",
                   describe_header_check(check, what, file, kPackageMagic, kPackageVersion, message));
        return false;
    }

    if (bytes.size() < kHeaderBytes)
    {
        log::error(log::Channel::Assets, "%s: too small for a package header", what);
        return false;
    }

    PackageHeader header;
    std::memcpy(static_cast<void*>(&header), bytes.data(), kHeaderBytes);
    const u64 toc_bytes = static_cast<u64>(header.entry_count) * kEntryBytes;

    // The FileHeader covers what follows it: the rest of the package header, then the TOC.
    if (header.toc_offset != kHeaderBytes || header.file.payload_bytes != kHeaderBytes - sizeof(FileHeader) + toc_bytes)
    {
        log::error(log::Channel::Assets, "%s: a TOC of %u entries at %u does not match its header's %u bytes", what,
                   header.entry_count, header.toc_offset, header.file.payload_bytes);
        return false;
    }

    if (header.data_sector < sectors_for(kHeaderBytes + toc_bytes))
    {
        log::error(log::Channel::Assets, "%s: its data starts at sector %u, inside the TOC", what, header.data_sector);
        return false;
    }

    // check_header proved the TOC is all there; the buffer is 8-aligned (kFileAlignment).
    const PackageEntry* const entries =
        static_cast<const PackageEntry*>(static_cast<const void*>(bytes.data() + kHeaderBytes));

    for (u32 i = 0; i < header.entry_count; ++i)
    {
        if (i > 0 && !(entries[i - 1].id < entries[i].id))
        {
            log::error(log::Channel::Assets, "%s: the TOC is not sorted at entry %016llx", what, entries[i].id.value);
            return false;
        }

        if (!check_entry(entries[i], header, file_bytes, what))
        {
            return false;
        }
    }

    return true;
}

bool Package::open(const char* path, sys::fs::AsyncReader& reader)
{
    EMBER_ASSERT_MSG(!is_open(), "assets: a Package is opened once");

    sys::fs::ReadFile file;
    if (!file.open(path))
    {
        log::error(log::Channel::Assets, "%s: the package does not open", path);
        return false;
    }

    PackageHeader header;
    if (file.size() < kHeaderBytes || file.read(&header, kHeaderBytes) != kHeaderBytes)
    {
        log::error(log::Channel::Assets, "%s: too small for a package", path);
        return false;
    }

    // The header's own sizes are checked against the file before they size an allocation.
    const u64 toc_bytes = static_cast<u64>(header.entry_count) * kEntryBytes;
    // The FileHeader's payload is the header's tail and the TOC; a damaged size reads no more TOC
    // than there is, and never less than the header.
    const u64 tail_bytes = kHeaderBytes - sizeof(FileHeader);
    const u64 covered_toc = header.file.payload_bytes > tail_bytes ? header.file.payload_bytes - tail_bytes : 0;
    const u64 read_bytes = kHeaderBytes + std::min(toc_bytes, covered_toc);

    if (read_bytes > file.size())
    {
        log::error(log::Channel::Assets, "%s: its TOC runs past the end of the file", path);
        return false;
    }

    m_toc = mem::make_unique<u8[]>(mem::Tag::Assets, static_cast<usize>(read_bytes), mem::Alignment::Align16);
    std::memcpy(m_toc.get(), &header, kHeaderBytes);
    const u32 toc_read = static_cast<u32>(read_bytes - kHeaderBytes);

    if (file.read(m_toc.get() + kHeaderBytes, toc_read) != toc_read)
    {
        log::error(log::Channel::Assets, "%s: its TOC did not read", path);
        m_toc.reset();
        return false;
    }

    if (!check_package({ m_toc.get(), static_cast<usize>(read_bytes) }, file.size(), path))
    {
        m_toc.reset(); // check_package said why
        return false;
    }

    m_file = reader.open(path);
    if (!m_file.is_open())
    {
        log::error(log::Channel::Assets, "%s: the loader could not open it (its file table is full?)", path);
        m_toc.reset();
        return false;
    }

    m_path.assign(path);
    m_entries = static_cast<const PackageEntry*>(static_cast<const void*>(m_toc.get() + kHeaderBytes));
    m_entry_count = header.entry_count;
    m_reader = &reader;
    return true;
}

void Package::close()
{
    if (!is_open())
    {
        return;
    }

    m_reader->close(m_file);
    m_reader = nullptr;
    m_file = {};
    m_entries = nullptr;
    m_entry_count = 0;
    m_toc.reset();
    m_path.clear();
}

const PackageEntry* Package::find(AssetId id) const
{
    const PackageEntry* const end = m_entries + m_entry_count;
    const PackageEntry* const found =
        std::lower_bound(m_entries, end, id, [](const PackageEntry& entry, AssetId key) { return entry.id < key; });

    return found != end && found->id == id ? found : nullptr;
}

} // namespace ember::assets
