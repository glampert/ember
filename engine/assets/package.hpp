// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: package.hpp
// Brief: A mounted `.epk` package (streaming.md §2, D-68): its header and TOC, read and checked
//        at mount, and its file open in the loader for the entries' reads.
//
// The checks are those of ember-pack's read_package: what the engine would read through (a
// header, the TOC's size and hash, the TOC's order for the binary search, each entry's range,
// storage and type) is refused when it is wrong, naming the package and the entry.
// ================================================================================================
#pragma once

#include "ember/engine/assets/asset_id.hpp"
#include "ember/engine/assets/formats/generated/package.hpp"
#include "ember/engine/containers/fixed_string.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/sys/fs/async_reader.hpp"

#include <span>

namespace ember::assets
{

// The AssetTypes there are (Displacement is the last).
constexpr u32 kAssetTypeCount = static_cast<u32>(AssetType::Displacement) + 1;

// Checks a package's header and TOC: `bytes` holds at least the header, `file_bytes` is the whole
// file's size. Logs what is wrong (naming `what`) and returns false.
bool check_package(std::span<const u8> bytes, u64 file_bytes, const char* what);

class Package final
{
public:
    Package() = default;
    ~Package() { close(); }

    Package(const Package&) = delete;
    Package& operator=(const Package&) = delete;

    // Main thread, at load time: reads the header and TOC (a ReadFile), checks them, and opens the
    // file in `reader` for the entries' reads. False, logged, when any of it fails.
    bool open(const char* path, sys::fs::AsyncReader& reader);
    // No read of the package may be pending: an assert (AsyncReader::close).
    void close();
    bool is_open() const { return m_reader != nullptr; }

    // The entry with that id (a binary search), or null.
    const PackageEntry* find(AssetId id) const;
    std::span<const PackageEntry> entries() const { return { m_entries, m_entry_count }; }

    sys::fs::FileId file() const { return m_file; }
    const char* path() const { return m_path.c_str(); }

private:
    FixedString<128> m_path;
    mem::UniquePtr<u8[]> m_toc; // the header and TOC, as read
    const PackageEntry* m_entries = nullptr;
    u32 m_entry_count = 0;
    sys::fs::AsyncReader* m_reader = nullptr;
    sys::fs::FileId m_file;
};

} // namespace ember::assets
