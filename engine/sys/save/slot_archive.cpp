// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: slot_archive.cpp
// Brief: The save slot format and the A/B copy choice (slot_archive.hpp).
//
// Derived from quake2-ps2: src/ps2/save/slot_archive.cpp (the header checks, NewestFirst, the
// target copy and its sequence). One payload per slot instead of quake2's entry table, sequences
// compared across their wrap, and no fallback past an incompatible newest copy.
// ================================================================================================

#include "ember/engine/sys/save/slot_archive.hpp"

#include "ember/engine/compression/compression.hpp"

#include <cstring>

namespace ember::sys::save::detail
{
namespace
{

constexpr u32 kHeaderCrcOffset = 92;
constexpr u32 kReservedOffset = 80;

void put_u32(std::span<u8> out, u32 offset, u32 value)
{
    for (u32 i = 0; i < 4; ++i)
    {
        out[offset + i] = static_cast<u8>(value >> (8 * i));
    }
}

void put_u64(std::span<u8> out, u32 offset, u64 value)
{
    put_u32(out, offset, static_cast<u32>(value));
    put_u32(out, offset + 4, static_cast<u32>(value >> 32));
}

u32 get_u32(std::span<const u8> in, u32 offset)
{
    u32 value = 0;
    for (u32 i = 0; i < 4; ++i)
    {
        value |= static_cast<u32>(in[offset + i]) << (8 * i);
    }
    return value;
}

u64 get_u64(std::span<const u8> in, u32 offset)
{
    return static_cast<u64>(get_u32(in, offset)) | (static_cast<u64>(get_u32(in, offset + 4)) << 32);
}

} // namespace

void encode_header(const ArchiveHeader& header, std::span<u8, kArchiveHeaderBytes> out)
{
    std::memset(out.data(), 0, out.size());
    put_u32(out, 0, kArchiveMagic);
    put_u32(out, 4, kArchiveVersion);
    put_u32(out, 8, kArchiveHeaderBytes);
    put_u32(out, 12, header.sequence);
    put_u32(out, 16, header.game_version);
    put_u32(out, 20, header.deflated ? kArchiveFlagDeflate : 0u);
    put_u32(out, 24, header.raw_bytes);
    put_u32(out, 28, header.raw_crc);
    put_u32(out, 32, header.packed_bytes);
    put_u32(out, 36, header.packed_crc);
    put_u64(out, 40, header.user_stamp);
    std::memcpy(out.data() + 48, header.label.c_str(), header.label.size()); // the rest stays NUL
    put_u32(out, kHeaderCrcOffset, compression::crc32(0, out.first(kHeaderCrcOffset)));
}

HeaderCheck decode_header(std::span<const u8, kArchiveHeaderBytes> bytes, u64 file_bytes, u32 game_version,
                          ArchiveHeader& out)
{
    if (get_u32(bytes, 0) != kArchiveMagic)
    {
        return HeaderCheck::Damaged;
    }

    // Another format version may lay its header out differently: its magic is all that is known.
    if (get_u32(bytes, 4) != kArchiveVersion)
    {
        return HeaderCheck::Incompatible;
    }

    if (get_u32(bytes, 8) != kArchiveHeaderBytes ||
        get_u32(bytes, kHeaderCrcOffset) != compression::crc32(0, bytes.first(kHeaderCrcOffset)))
    {
        return HeaderCheck::Damaged;
    }

    for (u32 i = kReservedOffset; i < kHeaderCrcOffset; ++i)
    {
        if (bytes[i] != 0)
        {
            return HeaderCheck::Damaged;
        }
    }

    const u32 flags = get_u32(bytes, 20);
    const char* label = reinterpret_cast<const char*>(bytes.data() + 48);
    const void* label_end = std::memchr(label, 0, kArchiveLabelBytes);
    if ((flags & ~kArchiveFlagDeflate) != 0 || label_end == nullptr)
    {
        return HeaderCheck::Damaged;
    }
    const usize label_length = static_cast<usize>(static_cast<const char*>(label_end) - label);

    out.sequence = get_u32(bytes, 12);
    out.game_version = get_u32(bytes, 16);
    out.deflated = (flags & kArchiveFlagDeflate) != 0;
    out.raw_bytes = get_u32(bytes, 24);
    out.raw_crc = get_u32(bytes, 28);
    out.packed_bytes = get_u32(bytes, 32);
    out.packed_crc = get_u32(bytes, 36);
    out.user_stamp = get_u64(bytes, 40);
    out.label.assign(std::string_view{ label, label_length });

    // A stored payload is the raw bytes; a deflated one is smaller (else it would be stored).
    const bool sizes_agree = out.deflated ? out.packed_bytes < out.raw_bytes : out.packed_bytes == out.raw_bytes;
    if (!sizes_agree || file_bytes != static_cast<u64>(kArchiveHeaderBytes) + out.packed_bytes)
    {
        return HeaderCheck::Damaged;
    }

    return out.game_version == game_version ? HeaderCheck::Valid : HeaderCheck::Incompatible;
}

CopyChoice choose_copies(const CopyState (&copies)[2])
{
    CopyChoice choice;

    for (u32 i = 0; i < 2; ++i)
    {
        const CopyState& copy = copies[i];
        if (!copy.present || copy.check == HeaderCheck::Damaged)
        {
            continue;
        }

        if (choice.newest < 0 || sequence_newer(copy.sequence, copies[choice.newest].sequence))
        {
            choice.newest = static_cast<s32>(i);
        }
    }

    if (choice.newest < 0)
    {
        choice.state = copies[0].present || copies[1].present ? SlotState::Corrupt : SlotState::Empty;
        choice.write_target = 0;
        choice.next_sequence = 1;
        return choice;
    }

    const CopyState& newest = copies[choice.newest];
    const u32 other = choice.newest == 0 ? 1u : 0u;
    choice.state = newest.check == HeaderCheck::Valid ? SlotState::Valid : SlotState::Incompatible;
    choice.write_target = other;
    choice.next_sequence = newest.sequence + 1;

    if (choice.state == SlotState::Valid && copies[other].present && copies[other].check == HeaderCheck::Valid)
    {
        choice.fallback = static_cast<s32>(other);
    }

    return choice;
}

} // namespace ember::sys::save::detail
