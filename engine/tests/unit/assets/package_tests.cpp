// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: package_tests.cpp
// Brief: Packages as ember-cook writes them (the build cooks engine/tests/data/assets/ into
//        data/packages/ember-unit-tests/): mounted and searched, and damaged copies refused, one
//        kind of damage each, with the header's hash made right again so each check is reached.
// ================================================================================================

#include "ember/engine/assets/asset_id.hpp"
#include "ember/engine/assets/package.hpp"
#include "ember/engine/hash.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;
using namespace ember::assets;

namespace
{

constexpr const char* kPackageA = "data/packages/ember-unit-tests/a.epk";

// The package's sector 0: its header and TOC, 16-aligned as Package reads them.
struct Sector
{
    alignas(16) u8 bytes[kSectorBytes];
    u64 file_bytes = 0;
};

bool read_sector(Sector& out)
{
    sys::fs::ReadFile file;
    if (!file.open(kPackageA))
    {
        return false;
    }
    out.file_bytes = file.size();
    return file.read(out.bytes, kSectorBytes) == kSectorBytes;
}

PackageHeader header_of(const Sector& sector)
{
    PackageHeader header;
    std::memcpy(static_cast<void*>(&header), sector.bytes, sizeof(header));
    return header;
}

PackageEntry* entries_of(Sector& sector)
{
    return static_cast<PackageEntry*>(static_cast<void*>(sector.bytes + sizeof(PackageHeader)));
}

// After a change to the header or TOC: the FileHeader's hash over them again.
void rehash(Sector& sector)
{
    PackageHeader header = header_of(sector);
    header.file.payload_hash = fnv1a32_bytes(sector.bytes + sizeof(FileHeader), header.file.payload_bytes);
    std::memcpy(sector.bytes, &header, sizeof(header));
}

bool accepted(const Sector& sector)
{
    return check_package(sector.bytes, sector.file_bytes, "damaged.epk");
}

} // namespace

EMBER_TEST(Package, MountsAndFindsEntries)
{
    sys::fs::AsyncReader reader;
    EMBER_REQUIRE(reader.init(4, 2));

    Package package;
    EMBER_REQUIRE(package.open(kPackageA, reader));
    EMBER_CHECK_EQ(static_cast<u32>(package.entries().size()), 3u);

    const PackageEntry* const config = package.find(asset_id("config.json"));
    const PackageEntry* const pattern = package.find(asset_id("pattern.bin"));
    const PackageEntry* const bytes = package.find(asset_id("bytes.bin"));
    EMBER_REQUIRE(config != nullptr && pattern != nullptr && bytes != nullptr);

    EMBER_CHECK(config->asset_type == AssetType::Json);
    EMBER_CHECK(pattern->compression == Compression::Deflate);
    EMBER_CHECK_EQ(pattern->bytes, 12016u); // a 16-byte header and the blob
    EMBER_CHECK(bytes->compression == Compression::None);
    EMBER_CHECK_EQ(bytes->bytes, 272u);

    // Laid out in the manifest's order, each from a sector.
    EMBER_CHECK(config->offset_sectors < pattern->offset_sectors);
    EMBER_CHECK(pattern->offset_sectors < bytes->offset_sectors);

    EMBER_CHECK(package.find(asset_id("missing.bin")) == nullptr);
    EMBER_CHECK(package.find(kNoAsset) == nullptr);

    package.close();
    EMBER_CHECK(!package.is_open());
}

EMBER_TEST(Package, RefusesAPathThatIsNotAPackage)
{
    sys::fs::AsyncReader reader;
    EMBER_REQUIRE(reader.init(4, 2));

    Package package;
    EMBER_CHECK(!package.open("data/packages/ember-unit-tests/missing.epk", reader));
    EMBER_CHECK(!package.is_open());
}

EMBER_TEST(Package, AcceptsTheCookedSector)
{
    Sector sector;
    EMBER_REQUIRE(read_sector(sector));
    EMBER_CHECK(accepted(sector));
}

EMBER_TEST(Package, RefusesDamagedHeaders)
{
    Sector good;
    EMBER_REQUIRE(read_sector(good));

    Sector magic = good;
    magic.bytes[0] = 'X';
    EMBER_CHECK(!accepted(magic));

    Sector version = good;
    version.bytes[4] = static_cast<u8>(kPackageVersion + 1);
    EMBER_CHECK(!accepted(version));

    Sector hash = good;
    hash.bytes[sizeof(PackageHeader) + 9] ^= 1; // the first entry, not rehashed
    EMBER_CHECK(!accepted(hash));

    Sector count = good;
    PackageHeader header = header_of(count);
    header.entry_count += 1; // the payload no longer matches the TOC
    std::memcpy(count.bytes, &header, sizeof(header));
    rehash(count);
    EMBER_CHECK(!accepted(count));

    Sector data = good;
    header = header_of(data);
    header.data_sector = 0; // inside the TOC
    std::memcpy(data.bytes, &header, sizeof(header));
    rehash(data);
    EMBER_CHECK(!accepted(data));
}

EMBER_TEST(Package, RefusesDamagedEntries)
{
    Sector good;
    EMBER_REQUIRE(read_sector(good));

    Sector unsorted = good;
    std::swap(entries_of(unsorted)[0], entries_of(unsorted)[1]);
    rehash(unsorted);
    EMBER_CHECK(!accepted(unsorted));

    Sector past_end = good;
    entries_of(past_end)[0].offset_sectors = 1000;
    rehash(past_end);
    EMBER_CHECK(!accepted(past_end));

    Sector raw_sizes = good;
    for (u32 i = 0; i < 3; ++i)
    {
        PackageEntry& entry = entries_of(raw_sizes)[i];
        if (entry.compression == Compression::None)
        {
            entry.bytes += 1; // raw, but the sizes differ
            break;
        }
    }
    rehash(raw_sizes);
    EMBER_CHECK(!accepted(raw_sizes));

    Sector type = good;
    entries_of(type)[0].asset_type = static_cast<AssetType>(200);
    rehash(type);
    EMBER_CHECK(!accepted(type));

    Sector storage = good;
    entries_of(storage)[0].compression = static_cast<Compression>(7);
    rehash(storage);
    EMBER_CHECK(!accepted(storage));

    Sector reserved = good;
    entries_of(reserved)[0].reserved = 1;
    rehash(reserved);
    EMBER_CHECK(!accepted(reserved));
}
