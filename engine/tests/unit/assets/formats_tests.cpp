// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: formats_tests.cpp
// Brief: The generated format headers and the header check (D-67). The byte vectors are the ones
//        ember-formats' tests/bytes.rs writes, so the Rust and C++ layouts are checked against each
//        other byte for byte; the generator's golden fixture is compiled here too, so every
//        construct it emits (arrays, nested structs, u16 enums) builds for the EE and the PC.
// ================================================================================================

#include "ember/engine/assets/file_header.hpp"
#include "ember/engine/assets/formats/generated/displacement.hpp"
#include "ember/engine/assets/formats/generated/material.hpp"
#include "ember/engine/assets/formats/generated/package.hpp"
#include "ember/engine/assets/formats/generated/texture.hpp"
#include "ember/engine/hash.hpp"
#include "ember/engine/test/test.hpp"
#include "ember/tools/crates/ember-formats/tests/data/fixture.hpp"

#include <cstring>
#include <string_view>

using namespace ember;
using namespace ember::assets;

namespace
{

// bytes.rs's FILE_HEADER_BYTES: an EPKG version 1 header, 0x1234 payload bytes, hash 0xDEADBEEF.
constexpr u8 kFileHeaderBytes[16] = { 0x45, 0x50, 0x4B, 0x47, 0x01, 0x00, 0x00, 0x00,
                                      0x34, 0x12, 0x00, 0x00, 0xEF, 0xBE, 0xAD, 0xDE };

// bytes.rs's PACKAGE_ENTRY_BYTES.
constexpr u8 kPackageEntryBytes[24] = { 0xEF, 0xCD, 0xAB, 0x89, 0x67, 0x45, 0x23, 0x01, 0x02, 0x00, 0x00, 0x00,
                                        0x64, 0x00, 0x00, 0x00, 0xC8, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00 };

// A cooked file: a header and a payload of "foobar" (FNV-1a 32 0xBF9CF968), 8-aligned, with room to
// misalign it and to cut it short.
struct alignas(8) TestFile
{
    u8 bytes[32] = {};
    usize size = 0;

    TestFile()
    {
        const FileHeader header{ kPackageMagic, kPackageVersion, 0, 6, 0xBF9CF968u };
        std::memcpy(static_cast<void*>(bytes), &header, sizeof(header));
        std::memcpy(bytes + sizeof(header), "foobar", 6);
        size = sizeof(header) + 6;
    }

    std::span<const u8> span() const { return { bytes, size }; }
};

HeaderCheck check(std::span<const u8> file, bool verify_hash = true)
{
    FileHeader header;
    return check_header(file, kPackageMagic, kPackageVersion, verify_hash, header);
}

} // namespace

EMBER_TEST(Formats, FileHeaderMatchesTheCookersBytes)
{
    FileHeader header;
    std::memcpy(static_cast<void*>(&header), kFileHeaderBytes, sizeof(header));

    EMBER_CHECK_EQ(header.magic, make_4cc('E', 'P', 'K', 'G'));
    EMBER_CHECK_EQ(header.magic, kPackageMagic);
    EMBER_CHECK_EQ(header.version, 1u);
    EMBER_CHECK_EQ(header.flags, 0u);
    EMBER_CHECK_EQ(header.payload_bytes, 0x1234u);
    EMBER_CHECK_EQ(header.payload_hash, 0xDEADBEEFu);
}

EMBER_TEST(Formats, PackageEntryMatchesTheCookersBytes)
{
    PackageEntry entry;
    std::memcpy(static_cast<void*>(&entry), kPackageEntryBytes, sizeof(entry));

    EMBER_CHECK_EQ(entry.id.value, 0x0123456789ABCDEFull);
    EMBER_CHECK_EQ(entry.offset_sectors, 2u);
    EMBER_CHECK_EQ(entry.stored_bytes, 100u);
    EMBER_CHECK_EQ(entry.bytes, 200u);
    EMBER_CHECK(entry.asset_type == AssetType::Texture);
    EMBER_CHECK(entry.compression == Compression::Deflate);
    EMBER_CHECK_EQ(entry.reserved, 0u);

    PackageEntry copy = entry;
    EMBER_CHECK(copy == entry);
    copy.bytes = 201;
    EMBER_CHECK(!(copy == entry));
}

EMBER_TEST(Formats, GeneratedConstants)
{
    EMBER_CHECK_EQ(kSectorBytes, 2048u);
    EMBER_CHECK_EQ(kPackageVersion, 2u);
    EMBER_CHECK_EQ(kTextureVersion, 3u);
    EMBER_CHECK_EQ(kMaterialMagic, make_4cc('E', 'M', 'A', 'T'));
    EMBER_CHECK_EQ(kDisplacementMagic, make_4cc('E', 'D', 'I', 'S'));
    EMBER_CHECK_EQ(kFixtureMagic, make_4cc('E', 'F', 'I', 'X'));
    EMBER_CHECK_EQ(kFixtureLimit, 300u);
    EMBER_CHECK_EQ(static_cast<u32>(Shape::Polygon), 3u);
    EMBER_CHECK_EQ(static_cast<u32>(sizeof(FixtureHeader::grid)), 6u);
}

EMBER_TEST(Formats, AcceptsAValidFile)
{
    const TestFile file;
    FileHeader header;

    EMBER_CHECK(check_header(file.span(), kPackageMagic, kPackageVersion, true, header) == HeaderCheck::Ok);
    EMBER_CHECK_EQ(header.payload_bytes, 6u);

    // Bytes past the payload belong to the file's own layout (a package's entries): allowed.
    TestFile longer;
    longer.size += 8;
    EMBER_CHECK(check(longer.span()) == HeaderCheck::Ok);
}

EMBER_TEST(Formats, RefusesEachKindOfBadFile)
{
    const TestFile file;
    EMBER_CHECK(check(file.span().first(sizeof(FileHeader) - 1)) == HeaderCheck::TooSmall);
    EMBER_CHECK(check({}) == HeaderCheck::TooSmall);
    EMBER_CHECK(check(file.span().first(sizeof(FileHeader) + 5)) == HeaderCheck::Truncated);

    TestFile magic;
    magic.bytes[0] = 'X';
    EMBER_CHECK(check(magic.span()) == HeaderCheck::BadMagic);

    TestFile version;
    version.bytes[4] = static_cast<u8>(kPackageVersion + 1); // a version this engine does not load
    EMBER_CHECK(check(version.span()) == HeaderCheck::BadVersion);

    TestFile damaged;
    damaged.bytes[sizeof(FileHeader) + 2] ^= 1;
    EMBER_CHECK(check(damaged.span()) == HeaderCheck::BadHash);
    EMBER_CHECK(check(damaged.span(), false) == HeaderCheck::Ok); // the hash only when asked
}

EMBER_TEST(Formats, RefusesAMisalignedFile)
{
    TestFile file;
    std::memmove(file.bytes + 4, file.bytes, file.size);

    FileHeader header;
    const HeaderCheck result =
        check_header(std::span<const u8>{ file.bytes + 4, file.size }, kPackageMagic, kPackageVersion, true, header);

    EMBER_CHECK(result == HeaderCheck::Misaligned);
    EMBER_CHECK_EQ(header.magic, kPackageMagic); // still read, for the message
}

EMBER_TEST(Formats, DescribesWhatItFound)
{
    TestFile version;
    version.bytes[4] = static_cast<u8>(kPackageVersion + 1); // a version this engine does not load
    FileHeader header;
    const HeaderCheck result = check_header(version.span(), kPackageMagic, kPackageVersion, true, header);

    char message[160];
    describe_header_check(result, "data/level.epk", header, kPackageMagic, kPackageVersion, message);
    EMBER_CHECK(std::string_view{ message } ==
                "data/level.epk: 'EPKG' version 3, but this engine loads version 2 (re-cook it)");

    TestFile magic;
    std::memcpy(magic.bytes,
                "\x01"
                "BCD",
                4);
    const HeaderCheck bad_magic = check_header(magic.span(), kPackageMagic, kPackageVersion, true, header);
    describe_header_check(bad_magic, "x", header, kPackageMagic, kPackageVersion, message);
    EMBER_CHECK(std::string_view{ message } == "x: starts with '?BCD' (0x44434201), not a 'EPKG' file");

    EMBER_CHECK(std::string_view{ header_check_name(HeaderCheck::Truncated) } == "Truncated");
}
