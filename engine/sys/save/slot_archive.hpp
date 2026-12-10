// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: slot_archive.hpp
// Brief: A save slot's file format and its A/B copies (system.md §4): the 96-byte header, its
//        checks, and which copy a read takes and a write replaces. Pure code over bytes, shared
//        by every device and unit-tested on both platforms. save-internal.
//
// A copy is one file: the header, then the payload (raw deflate, or the raw bytes when deflate
// would not shrink them). Little-endian, written byte by byte:
//    0  magic 'EMBS'        16  game_version     32  packed_bytes    48  label[32] (NUL-padded)
//    4  version             20  flags (1 deflate) 36  packed_crc     80  reserved[12] (zero)
//    8  header_bytes (96)   24  raw_bytes        40  user_stamp u64  92  header_crc (bytes 0..91)
//   12  sequence            28  raw_crc
// CRCs are zlib's CRC-32 (compression::crc32).
// ================================================================================================
#pragma once

#include "ember/engine/bits.hpp"
#include "ember/engine/containers/fixed_string.hpp"
#include "ember/engine/sys/save.hpp"

#include <span>

namespace ember::sys::save::detail
{

constexpr u32 kArchiveMagic = make_4cc('E', 'M', 'B', 'S');
static_assert(kArchiveMagic == 0x53424D45u, "the archive magic is unchanged");

constexpr u32 kArchiveVersion = 1;
constexpr u32 kArchiveHeaderBytes = 96;
constexpr u32 kArchiveLabelBytes = 32;
constexpr u32 kArchiveFlagDeflate = 1;

struct ArchiveHeader
{
    u32 sequence = 0;
    u32 game_version = 0;
    bool deflated = false;
    u32 raw_bytes = 0;
    u32 raw_crc = 0;
    u32 packed_bytes = 0;
    u32 packed_crc = 0;
    u64 user_stamp = 0;
    FixedString<kArchiveLabelBytes> label; // at most 31 characters
};

void encode_header(const ArchiveHeader& header, std::span<u8, kArchiveHeaderBytes> out);

enum class HeaderCheck : u8
{
    Valid,
    Incompatible, // an intact header from another format version or game version
    Damaged,      // anything else: wrong magic or CRC, a size that disagrees with the file, ...
};

// file_bytes: the whole copy's size, which must be the header plus the payload exactly.
HeaderCheck decode_header(std::span<const u8, kArchiveHeaderBytes> bytes, u64 file_bytes, u32 game_version,
                          ArchiveHeader& out);

// Serial-number order: a newer than b, across the wrap from 0xFFFFFFFF to 0.
constexpr bool sequence_newer(u32 a, u32 b)
{
    return static_cast<s32>(a - b) > 0;
}

// What a slot's two copies (A and B) were found to be.
struct CopyState
{
    bool present = false; // the file exists
    HeaderCheck check = HeaderCheck::Damaged;
    u32 sequence = 0;
};

struct CopyChoice
{
    SlotState state = SlotState::Empty;
    s32 newest = -1;      // the copy a read takes (0: A, 1: B); -1 when there is none
    s32 fallback = -1;    // a valid older copy, for a read whose newest payload fails its CRC
    u32 write_target = 0; // the copy a write replaces: never the newest intact one
    u32 next_sequence = 1;
};

// The newest intact header decides the slot: Valid when compatible, Incompatible otherwise (no
// fallback past it: a newer save from another build is the player's latest, and loading the older
// one would roll their progress back). Copies present but none intact: Corrupt. A tie goes to A.
CopyChoice choose_copies(const CopyState (&copies)[2]);

} // namespace ember::sys::save::detail
