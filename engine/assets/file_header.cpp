// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: file_header.cpp
// Brief: The cooked files' header check and its messages (file_header.hpp).
// ================================================================================================

#include "ember/engine/assets/file_header.hpp"

#include "ember/engine/hash.hpp"

#include <cstdio>
#include <cstring>

namespace ember::assets
{

namespace
{

// The four characters of a magic for a message, '?' for any that is not printable.
void magic_text(u32 magic, char (&out)[5])
{
    for (u32 i = 0; i < 4; ++i)
    {
        const char c = static_cast<char>((magic >> (i * 8)) & 0xFFu);
        out[i] = (c >= ' ' && c <= '~') ? c : '?';
    }

    out[4] = '\0';
}

} // namespace

const char* header_check_name(HeaderCheck check)
{
    switch (check)
    {
    case HeaderCheck::Ok: return "Ok";
    case HeaderCheck::TooSmall: return "TooSmall";
    case HeaderCheck::Misaligned: return "Misaligned";
    case HeaderCheck::BadMagic: return "BadMagic";
    case HeaderCheck::BadVersion: return "BadVersion";
    case HeaderCheck::Truncated: return "Truncated";
    case HeaderCheck::BadHash: return "BadHash";
    }

    return "?";
}

HeaderCheck check_header(std::span<const u8> file, u32 magic, u16 version, bool verify_hash, FileHeader& out)
{
    out = FileHeader{};

    if (file.size() < sizeof(FileHeader))
    {
        return HeaderCheck::TooSmall;
    }

    // Copied, not cast: the header is read even from a misaligned file, for the message.
    std::memcpy(static_cast<void*>(&out), file.data(), sizeof(FileHeader));

    if ((reinterpret_cast<usize>(file.data()) & (kFileAlignment - 1)) != 0)
    {
        return HeaderCheck::Misaligned;
    }

    if (out.magic != magic)
    {
        return HeaderCheck::BadMagic;
    }

    if (out.version != version)
    {
        return HeaderCheck::BadVersion;
    }

    const usize available = file.size() - sizeof(FileHeader);

    if (out.payload_bytes > available)
    {
        return HeaderCheck::Truncated;
    }

    if (verify_hash && fnv1a32_bytes(file.data() + sizeof(FileHeader), out.payload_bytes) != out.payload_hash)
    {
        return HeaderCheck::BadHash;
    }

    return HeaderCheck::Ok;
}

const char* describe_header_check(HeaderCheck check, const char* what, const FileHeader& found, u32 magic, u16 version,
                                  std::span<char> out)
{
    if (out.empty())
    {
        return "";
    }

    char expected_magic[5];
    char found_magic[5];
    magic_text(magic, expected_magic);
    magic_text(found.magic, found_magic);

    switch (check)
    {
    case HeaderCheck::Ok:
        std::snprintf(out.data(), out.size(), "%s: a valid '%s' file, version %u", what, expected_magic,
                      static_cast<u32>(version));
        break;

    case HeaderCheck::TooSmall:
        std::snprintf(out.data(), out.size(), "%s: too small to be a cooked file (no %u-byte header)", what,
                      static_cast<u32>(sizeof(FileHeader)));
        break;

    case HeaderCheck::Misaligned:
        std::snprintf(out.data(), out.size(), "%s: loaded at an address that is not %u-byte aligned", what,
                      static_cast<u32>(kFileAlignment));
        break;

    case HeaderCheck::BadMagic:
        std::snprintf(out.data(), out.size(), "%s: starts with '%s' (0x%08x), not a '%s' file", what, found_magic,
                      found.magic, expected_magic);
        break;

    case HeaderCheck::BadVersion:
        std::snprintf(out.data(), out.size(), "%s: '%s' version %u, but this engine loads version %u (re-cook it)",
                      what, expected_magic, static_cast<u32>(found.version), static_cast<u32>(version));
        break;

    case HeaderCheck::Truncated:
        std::snprintf(out.data(), out.size(), "%s: truncated: its header promises %u payload bytes", what,
                      found.payload_bytes);
        break;

    case HeaderCheck::BadHash:
        std::snprintf(out.data(), out.size(), "%s: its payload does not match its hash 0x%08x (damaged)", what,
                      found.payload_hash);
        break;
    }

    return out.data();
}

} // namespace ember::assets
