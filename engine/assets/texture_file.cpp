// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: texture_file.cpp
// Brief: The `.etex` checks (texture_file.hpp).
// ================================================================================================

#include "ember/engine/assets/texture_file.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/assets/decode/gs_swizzle.hpp"
#include "ember/engine/assets/file_header.hpp"
#include "ember/engine/bits.hpp"
#include "ember/engine/mem/mem.hpp"

#include <cstring>

namespace ember::assets
{

namespace
{

constexpr u32 kMaxSide = 1024;
constexpr u32 kUploadBufferWidth = 64; // the rects' PSMCT32 buffer: DBW 1
constexpr u32 kMaxTransferY = 2048;    // TRXPOS's DSAY has 11 bits

decode::GsPsm psm_of(TexelFormat format)
{
    switch (format)
    {
    case TexelFormat::Rgba32: return decode::GsPsm::Ct32;
    case TexelFormat::Indexed8: return decode::GsPsm::T8;
    case TexelFormat::Indexed4: return decode::GsPsm::T4;
    case TexelFormat::Rgba5551: return decode::GsPsm::Ct16;
    }
    return decode::GsPsm::Ct32;
}

// A whole CLUT for either indexed format (the renderer copies it into a palette slot as it is),
// unless the game makes the palette (kTextureNoPalette).
u32 palette_colors_of(TexelFormat format, u16 flags)
{
    const bool indexed = format == TexelFormat::Indexed8 || format == TexelFormat::Indexed4;
    return indexed && (flags & kTextureNoPalette) == 0 ? 256u : 0u;
}

// A section of `bytes` at `offset` lies in a file of `size` (u64: no u32 sum wraps).
bool inside(u32 offset, u64 bytes, usize size)
{
    return static_cast<u64>(offset) + bytes <= static_cast<u64>(size);
}

bool levels_fit(const TextureHeader& header)
{
    const bool indexed = header.format == TexelFormat::Indexed8 || header.format == TexelFormat::Indexed4;

    for (u32 l = 0; l < header.levels; ++l)
    {
        const TextureLevel& level = header.level[l];
        const u32 width = header.width >> l != 0 ? header.width >> l : 1u;
        const u32 height = header.height >> l != 0 ? header.height >> l : 1u;
        const u32 least_width = (width + 63) / 64;

        if (level.width != width || level.height != height) [[unlikely]]
        {
            return false;
        }

        // The texels a row of the buffer holds, at least the level's; even for PSMT8 and PSMT4.
        if (level.buffer_width < least_width || level.buffer_width > 32 || (indexed && (level.buffer_width & 1u) != 0))
            [[unlikely]]
        {
            return false;
        }
    }

    return true;
}

bool levels_inside(const TextureHeader& header)
{
    const decode::GsPsm psm = psm_of(header.format);

    // A region from the buffer's origin reaches its highest block at its far corner.
    for (u32 l = 0; l < header.levels; ++l)
    {
        const TextureLevel& level = header.level[l];
        const u32 far = decode::gs_block_number(psm, level.width - 1u, level.height - 1u, 0, level.buffer_width);

        if (static_cast<u64>(level.block) + far >= header.blocks) [[unlikely]]
        {
            return false;
        }
    }

    return true;
}

bool rect_fits(const TextureRect& rect, const TextureHeader& header)
{
    const u32 x = rect.x;
    const u32 y = rect.y;
    const u32 width = rect.width;
    const u32 height = rect.height;

    const bool shape = width != 0 && height != 0 && x % 8 == 0 && y % 8 == 0 && width % 8 == 0 && height % 8 == 0 &&
                       x + width <= kUploadBufferWidth && y + height <= kMaxTransferY &&
                       rect.block % decode::kGsPageBlocks == 0;
    if (!shape) [[unlikely]]
    {
        return false;
    }

    const u32 far = decode::gs_block_number(decode::GsPsm::Ct32, x + width - 1u, y + height - 1u, rect.block, 1);
    const u64 qwords = static_cast<u64>(width) * height / 4;
    return far < header.blocks && static_cast<u64>(rect.qword_offset) + qwords <= header.upload_qwords;
}

} // namespace

const char* texture_file_check_name(TextureFileCheck check)
{
    switch (check)
    {
    case TextureFileCheck::Ok: return "Ok";
    case TextureFileCheck::TooSmall: return "TooSmall";
    case TextureFileCheck::BadFormat: return "BadFormat";
    case TextureFileCheck::BadSize: return "BadSize";
    case TextureFileCheck::BadLevels: return "BadLevels";
    case TextureFileCheck::BadPalette: return "BadPalette";
    case TextureFileCheck::BadSection: return "BadSection";
    case TextureFileCheck::BadRect: return "BadRect";
    case TextureFileCheck::BadCoverage: return "BadCoverage";
    case TextureFileCheck::LevelOutside: return "LevelOutside";
    }
    return "?";
}

TextureFileCheck parse_texture_file(std::span<const u8> file, TextureFile& out)
{
    out = {};

    if (file.size() < sizeof(TextureHeader) || (reinterpret_cast<usize>(file.data()) & (kFileAlignment - 1)) != 0)
        [[unlikely]]
    {
        return TextureFileCheck::TooSmall;
    }

    const TextureHeader& header = *static_cast<const TextureHeader*>(static_cast<const void*>(file.data()));

    if (static_cast<u8>(header.format) > static_cast<u8>(TexelFormat::Rgba5551)) [[unlikely]]
    {
        return TextureFileCheck::BadFormat;
    }

    if (!is_power_of_two(header.width) || !is_power_of_two(header.height) || header.width > kMaxSide ||
        header.height > kMaxSide) [[unlikely]]
    {
        return TextureFileCheck::BadSize;
    }

    if (header.levels == 0 || header.levels > kTextureMaxLevels || !levels_fit(header)) [[unlikely]]
    {
        return TextureFileCheck::BadLevels;
    }

    const bool no_palette_direct = (header.file.flags & kTextureNoPalette) != 0 &&
                                   (header.format == TexelFormat::Rgba32 || header.format == TexelFormat::Rgba5551);
    if (header.palette_colors != palette_colors_of(header.format, header.file.flags) || no_palette_direct) [[unlikely]]
    {
        return TextureFileCheck::BadPalette;
    }

    const usize size = file.size();
    const bool sections = inside(header.palette_offset, static_cast<u64>(header.palette_colors) * 4u, size) &&
                          inside(header.rect_offset, static_cast<u64>(header.rect_count) * sizeof(TextureRect), size) &&
                          inside(header.upload_offset, static_cast<u64>(header.upload_qwords) * 16u, size) &&
                          header.palette_offset % alignof(u32) == 0 && header.rect_offset % alignof(TextureRect) == 0 &&
                          header.upload_offset % 16 == 0 && header.rect_count != 0 && header.upload_qwords != 0 &&
                          header.blocks != 0;
    if (!sections) [[unlikely]]
    {
        return TextureFileCheck::BadSection;
    }

    const std::span<const TextureRect> rects{
        static_cast<const TextureRect*>(static_cast<const void*>(file.data() + header.rect_offset)), header.rect_count
    };

    // Every rect inside its page, the image and the upload; together as many blocks as the image.
    u64 covered = 0;
    for (const TextureRect& rect : rects)
    {
        if (!rect_fits(rect, header)) [[unlikely]]
        {
            return TextureFileCheck::BadRect;
        }
        covered += static_cast<u64>(rect.width) * static_cast<u64>(rect.height) / 64u;
    }

    if (covered != header.blocks ||
        static_cast<u64>(header.upload_qwords) * 16u != static_cast<u64>(header.blocks) * 256u) [[unlikely]]
    {
        return TextureFileCheck::BadCoverage;
    }

    if (!levels_inside(header)) [[unlikely]]
    {
        return TextureFileCheck::LevelOutside;
    }

    out.header = &header;
    out.clut = { static_cast<const u32*>(static_cast<const void*>(file.data() + header.palette_offset)),
                 header.palette_colors };
    out.levels = { header.level, header.levels };
    out.rects = rects;
    out.upload = file.subspan(header.upload_offset, static_cast<usize>(header.upload_qwords) * 16u);
    return TextureFileCheck::Ok;
}

bool decode_texture_level(const TextureFile& file, u32 level, std::span<u8> out, mem::Tag tag)
{
    using namespace decode;
    EMBER_ASSERT(file.header != nullptr && level < file.levels.size());

    const TextureLevel& info = file.levels[level];
    const GsPsm psm = psm_of(file.header->format);
    if (out.size() < linear_bytes(psm, info.width, info.height)) [[unlikely]]
    {
        return false;
    }

    // The memory image as the GS would hold it: each rect written as PSMCT32 at DBW 1.
    const usize memory_bytes = static_cast<usize>(file.header->blocks) * kGsBlockBytes;
    const mem::UniquePtr<u8[]> memory = mem::make_unique<u8[]>(tag, memory_bytes);
    const std::span<u8> image{ memory.get(), memory_bytes };

    for (const TextureRect& rect : file.rects)
    {
        const u8* words = file.upload.data() + static_cast<usize>(rect.qword_offset) * 16u;
        for (u32 y = 0; y < rect.height; ++y)
        {
            for (u32 x = 0; x < rect.width; ++x, words += 4)
            {
                u32 word;
                std::memcpy(&word, words, 4);
                if (!write_gs_pixel(image, GsPsm::Ct32, rect.block, 1, rect.x + x, rect.y + y, word)) [[unlikely]]
                {
                    return false;
                }
            }
        }
    }

    return decode_level(image, psm, info.block, info.buffer_width, info.width, info.height, out);
}

} // namespace ember::assets
