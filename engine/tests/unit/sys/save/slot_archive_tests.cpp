// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: slot_archive_tests.cpp
// Brief: The save slot format (engine/sys/save/slot_archive.hpp): header round trips, every kind
//        of damage, other versions, and which copy a read takes and a write replaces.
// ================================================================================================

#include "ember/engine/compression/compression.hpp"
#include "ember/engine/sys/save/slot_archive.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;
using namespace ember::sys::save;
using namespace ember::sys::save::detail;

namespace
{

constexpr u32 kGame = 0x1234;

ArchiveHeader sample_header()
{
    ArchiveHeader header;
    header.sequence = 7;
    header.game_version = kGame;
    header.deflated = true;
    header.raw_bytes = 5000;
    header.raw_crc = 0xDEADBEEF;
    header.packed_bytes = 1200;
    header.packed_crc = 0x01020304;
    header.user_stamp = 0x1122334455667788ull;
    header.label.assign("Level 3, 2h 10m");
    return header;
}

u64 file_bytes_of(const ArchiveHeader& header)
{
    return kArchiveHeaderBytes + header.packed_bytes;
}

HeaderCheck decode(const u8 (&bytes)[kArchiveHeaderBytes], u64 file_bytes, ArchiveHeader& out, u32 game = kGame)
{
    return decode_header(std::span<const u8, kArchiveHeaderBytes>{ bytes }, file_bytes, game, out);
}

CopyState copy(HeaderCheck check, u32 sequence)
{
    CopyState state;
    state.present = true;
    state.check = check;
    state.sequence = sequence;
    return state;
}

} // namespace

EMBER_TEST(SlotArchive, HeaderRoundTrips)
{
    const ArchiveHeader header = sample_header();
    u8 bytes[kArchiveHeaderBytes];
    encode_header(header, bytes);

    // The documented layout: magic "EMBS", the label at 48, the CRC of bytes 0..91 at 92.
    EMBER_CHECK(std::memcmp(bytes, "EMBS", 4) == 0);
    EMBER_CHECK(std::memcmp(bytes + 48, "Level 3, 2h 10m", 16) == 0);
    const u32 crc = compression::crc32(0, { bytes, 92 });
    EMBER_CHECK_EQ(static_cast<u32>(bytes[92] | bytes[93] << 8 | bytes[94] << 16 | bytes[95] << 24), crc);

    ArchiveHeader back;
    EMBER_REQUIRE(decode(bytes, file_bytes_of(header), back) == HeaderCheck::Valid);
    EMBER_CHECK_EQ(back.sequence, 7u);
    EMBER_CHECK_EQ(back.game_version, kGame);
    EMBER_CHECK(back.deflated);
    EMBER_CHECK_EQ(back.raw_bytes, 5000u);
    EMBER_CHECK_EQ(back.raw_crc, 0xDEADBEEFu);
    EMBER_CHECK_EQ(back.packed_bytes, 1200u);
    EMBER_CHECK_EQ(back.packed_crc, 0x01020304u);
    EMBER_CHECK_EQ(back.user_stamp, 0x1122334455667788ull);
    EMBER_CHECK(back.label.view() == "Level 3, 2h 10m");
}

EMBER_TEST(SlotArchive, EveryFlippedByteIsDamage)
{
    const ArchiveHeader header = sample_header();
    u8 good[kArchiveHeaderBytes];
    encode_header(header, good);

    for (u32 i = 0; i < kArchiveHeaderBytes; ++i)
    {
        u8 bytes[kArchiveHeaderBytes];
        std::memcpy(bytes, good, sizeof(bytes));
        bytes[i] ^= 0x40;

        ArchiveHeader back;
        const HeaderCheck check = decode(bytes, file_bytes_of(header), back);
        // A flipped version byte is another format version: intact as far as anyone can tell.
        const bool version_byte = i >= 4 && i < 8;
        EMBER_CHECK(check == (version_byte ? HeaderCheck::Incompatible : HeaderCheck::Damaged));
    }
}

EMBER_TEST(SlotArchive, FileSizeMustMatch)
{
    const ArchiveHeader header = sample_header();
    u8 bytes[kArchiveHeaderBytes];
    encode_header(header, bytes);

    ArchiveHeader back;
    EMBER_CHECK(decode(bytes, file_bytes_of(header) - 1, back) == HeaderCheck::Damaged); // a cut write
    EMBER_CHECK(decode(bytes, file_bytes_of(header) + 1, back) == HeaderCheck::Damaged);
    EMBER_CHECK(decode(bytes, kArchiveHeaderBytes, back) == HeaderCheck::Damaged);
}

EMBER_TEST(SlotArchive, PayloadSizesMustAgree)
{
    ArchiveHeader header = sample_header();
    u8 bytes[kArchiveHeaderBytes];
    ArchiveHeader back;

    // Stored: the payload is the raw bytes.
    header.deflated = false;
    header.packed_bytes = header.raw_bytes;
    encode_header(header, bytes);
    EMBER_CHECK(decode(bytes, file_bytes_of(header), back) == HeaderCheck::Valid);

    header.packed_bytes = header.raw_bytes - 1;
    encode_header(header, bytes);
    EMBER_CHECK(decode(bytes, file_bytes_of(header), back) == HeaderCheck::Damaged);

    // Deflated: strictly smaller (an equal size would have been stored).
    header.deflated = true;
    header.packed_bytes = header.raw_bytes;
    encode_header(header, bytes);
    EMBER_CHECK(decode(bytes, file_bytes_of(header), back) == HeaderCheck::Damaged);
}

EMBER_TEST(SlotArchive, OtherGameVersionsAreIncompatible)
{
    const ArchiveHeader header = sample_header();
    u8 bytes[kArchiveHeaderBytes];
    encode_header(header, bytes);

    ArchiveHeader back;
    EMBER_CHECK(decode(bytes, file_bytes_of(header), back, kGame + 1) == HeaderCheck::Incompatible);
}

EMBER_TEST(SlotArchive, LabelsAreBounded)
{
    ArchiveHeader header = sample_header();
    header.label.assign("0123456789012345678901234567890"); // 31: the most
    u8 bytes[kArchiveHeaderBytes];
    encode_header(header, bytes);

    ArchiveHeader back;
    EMBER_REQUIRE(decode(bytes, file_bytes_of(header), back) == HeaderCheck::Valid);
    EMBER_CHECK_EQ(back.label.size(), 31u);
}

EMBER_TEST(SlotArchive, SequencesWrap)
{
    EMBER_CHECK(sequence_newer(2, 1));
    EMBER_CHECK(!sequence_newer(1, 2));
    EMBER_CHECK(!sequence_newer(5, 5));
    EMBER_CHECK(sequence_newer(0, 0xFFFFFFFFu)); // the copy written after the wrap
    EMBER_CHECK(sequence_newer(3, 0xFFFFFFF0u));
    EMBER_CHECK(!sequence_newer(0xFFFFFFFFu, 0));
}

EMBER_TEST(SlotArchive, ChoosesTheNewestIntactCopy)
{
    // Empty, one copy, both copies.
    CopyChoice choice = choose_copies({ CopyState{}, CopyState{} });
    EMBER_CHECK(choice.state == SlotState::Empty);
    EMBER_CHECK_EQ(choice.write_target, 0u);
    EMBER_CHECK_EQ(choice.next_sequence, 1u);

    choice = choose_copies({ copy(HeaderCheck::Valid, 4), CopyState{} });
    EMBER_CHECK(choice.state == SlotState::Valid);
    EMBER_CHECK_EQ(choice.newest, 0);
    EMBER_CHECK_EQ(choice.fallback, -1);
    EMBER_CHECK_EQ(choice.write_target, 1u);
    EMBER_CHECK_EQ(choice.next_sequence, 5u);

    choice = choose_copies({ copy(HeaderCheck::Valid, 4), copy(HeaderCheck::Valid, 5) });
    EMBER_CHECK_EQ(choice.newest, 1);
    EMBER_CHECK_EQ(choice.fallback, 0);
    EMBER_CHECK_EQ(choice.write_target, 0u);
    EMBER_CHECK_EQ(choice.next_sequence, 6u);

    // Across the wrap: 0 follows 0xFFFFFFFF.
    choice = choose_copies({ copy(HeaderCheck::Valid, 0xFFFFFFFFu), copy(HeaderCheck::Valid, 0) });
    EMBER_CHECK_EQ(choice.newest, 1);
    EMBER_CHECK_EQ(choice.next_sequence, 1u);

    // A tie goes to A.
    choice = choose_copies({ copy(HeaderCheck::Valid, 9), copy(HeaderCheck::Valid, 9) });
    EMBER_CHECK_EQ(choice.newest, 0);
    EMBER_CHECK_EQ(choice.write_target, 1u);
}

EMBER_TEST(SlotArchive, DamageAndOtherVersions)
{
    // A half-written newer copy: the older one stands, and the damaged one is what a write replaces.
    CopyChoice choice = choose_copies({ copy(HeaderCheck::Valid, 4), copy(HeaderCheck::Damaged, 0) });
    EMBER_CHECK(choice.state == SlotState::Valid);
    EMBER_CHECK_EQ(choice.newest, 0);
    EMBER_CHECK_EQ(choice.write_target, 1u);

    // Nothing intact.
    choice = choose_copies({ copy(HeaderCheck::Damaged, 0), CopyState{} });
    EMBER_CHECK(choice.state == SlotState::Corrupt);
    EMBER_CHECK_EQ(choice.newest, -1);

    // A newer save from another version: no rolling back to the older compatible one.
    choice = choose_copies({ copy(HeaderCheck::Valid, 4), copy(HeaderCheck::Incompatible, 5) });
    EMBER_CHECK(choice.state == SlotState::Incompatible);
    EMBER_CHECK_EQ(choice.fallback, -1);
    EMBER_CHECK_EQ(choice.write_target, 0u);  // a save now replaces the older copy
    EMBER_CHECK_EQ(choice.next_sequence, 6u); // and wins over the other version's

    // An older copy from another version does not block the newer one.
    choice = choose_copies({ copy(HeaderCheck::Incompatible, 3), copy(HeaderCheck::Valid, 4) });
    EMBER_CHECK(choice.state == SlotState::Valid);
    EMBER_CHECK_EQ(choice.newest, 1);
    EMBER_CHECK_EQ(choice.fallback, -1); // never fall back to another version
}
