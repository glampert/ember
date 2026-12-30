// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: gs_swizzle.cpp
// Brief: The GS memory model (gs_swizzle.hpp).
//
// Ported from doom3-bfg-ps2: src/tools/assets/gs_memory.cpp (the author's own code, D-1).
// ================================================================================================

#include "ember/engine/assets/decode/gs_swizzle.hpp"

namespace ember::assets::decode
{

namespace
{

// Address tables (GS manual 8.3): blocks within a page, then the pixel's unit within its block.
// PSMT8 shares PSMCT32's block arrangement and PSMT4 shares PSMCT16's.

constexpr u8 kBlocks32[4][8] = {
    { 0, 1, 4, 5, 16, 17, 20, 21 },
    { 2, 3, 6, 7, 18, 19, 22, 23 },
    { 8, 9, 12, 13, 24, 25, 28, 29 },
    { 10, 11, 14, 15, 26, 27, 30, 31 },
};

constexpr u8 kBlocks16[8][4] = {
    { 0, 2, 8, 10 },    { 1, 3, 9, 11 },    { 4, 6, 12, 14 },   { 5, 7, 13, 15 },
    { 16, 18, 24, 26 }, { 17, 19, 25, 27 }, { 20, 22, 28, 30 }, { 21, 23, 29, 31 },
};

// The first column of each block; the others follow by the per-format rules below.
constexpr u8 kColumn32[2][8] = { { 0, 1, 4, 5, 8, 9, 12, 13 }, { 2, 3, 6, 7, 10, 11, 14, 15 } };

constexpr u8 kColumn16[2][16] = {
    { 0, 2, 8, 10, 16, 18, 24, 26, 1, 3, 9, 11, 17, 19, 25, 27 },
    { 4, 6, 12, 14, 20, 22, 28, 30, 5, 7, 13, 15, 21, 23, 29, 31 },
};

// Rows 0-3 of a PSMT8 block (one 64-byte column); rows 4-7 are these XOR 96, rows 8-15 add 128.
constexpr u8 kColumn8[4][16] = {
    { 0, 4, 16, 20, 32, 36, 48, 52, 2, 6, 18, 22, 34, 38, 50, 54 },
    { 8, 12, 24, 28, 40, 44, 56, 60, 10, 14, 26, 30, 42, 46, 58, 62 },
    { 33, 37, 49, 53, 1, 5, 17, 21, 35, 39, 51, 55, 3, 7, 19, 23 },
    { 41, 45, 57, 61, 9, 13, 25, 29, 43, 47, 59, 63, 11, 15, 27, 31 },
};

// Rows 0-3 of a PSMT4 block, in nibbles; rows 4-7 are these XOR 192, rows 8-15 add 256.
constexpr u16 kColumn4[4][32] = {
    { 0, 8,  32, 40, 64, 72, 96,  104, 2, 10, 34, 42, 66, 74, 98,  106,
      4, 12, 36, 44, 68, 76, 100, 108, 6, 14, 38, 46, 70, 78, 102, 110 },
    { 16, 24, 48, 56, 80, 88, 112, 120, 18, 26, 50, 58, 82, 90, 114, 122,
      20, 28, 52, 60, 84, 92, 116, 124, 22, 30, 54, 62, 86, 94, 118, 126 },
    { 65, 73, 97,  105, 1, 9,  33, 41, 67, 75, 99,  107, 3, 11, 35, 43,
      69, 77, 101, 109, 5, 13, 37, 45, 71, 79, 103, 111, 7, 15, 39, 47 },
    { 81, 89, 113, 121, 17, 25, 49, 57, 83, 91, 115, 123, 19, 27, 51, 59,
      85, 93, 117, 125, 21, 29, 53, 61, 87, 95, 119, 127, 23, 31, 55, 63 },
};

// The pixel's unit across the whole image, or false outside it.
bool locate(usize memory_bytes, GsPsm psm, u32 bp, u32 bw, u32 x, u32 y, usize& unit)
{
    if (bw == 0)
    {
        return false;
    }

    const u32 block = gs_block_number(psm, x, y, bp, bw);
    if (static_cast<usize>(block) >= memory_bytes / kGsBlockBytes)
    {
        return false;
    }

    const usize units_per_block = kGsBlockBytes * 8 / gs_bits_per_pixel(psm);
    unit = static_cast<usize>(block) * units_per_block + gs_unit_in_block(psm, x, y);
    return true;
}

// A linear texel: what an IMAGE transfer carries at index `i` (row-major).
u32 linear_texel(std::span<const u8> texels, GsPsm psm, usize i)
{
    switch (psm)
    {
    case GsPsm::Ct32:
        return static_cast<u32>(texels[i * 4]) | (static_cast<u32>(texels[i * 4 + 1]) << 8) |
               (static_cast<u32>(texels[i * 4 + 2]) << 16) | (static_cast<u32>(texels[i * 4 + 3]) << 24);
    case GsPsm::Ct16: return static_cast<u32>(texels[i * 2]) | (static_cast<u32>(texels[i * 2 + 1]) << 8);
    case GsPsm::T8: return texels[i];
    case GsPsm::T4:
        return (i & 1) != 0 ? static_cast<u32>(texels[i / 2] >> 4) : static_cast<u32>(texels[i / 2] & 0x0Fu);
    }

    return 0;
}

void set_linear_texel(std::span<u8> texels, GsPsm psm, usize i, u32 value)
{
    switch (psm)
    {
    case GsPsm::Ct32:
        for (usize b = 0; b < 4; ++b)
        {
            texels[i * 4 + b] = static_cast<u8>(value >> (8 * b));
        }
        break;
    case GsPsm::Ct16:
        texels[i * 2] = static_cast<u8>(value);
        texels[i * 2 + 1] = static_cast<u8>(value >> 8);
        break;
    case GsPsm::T8: texels[i] = static_cast<u8>(value); break;
    case GsPsm::T4:
    {
        u8& byte = texels[i / 2];
        const u8 nibble = static_cast<u8>(value & 0x0Fu);
        byte = (i & 1) != 0 ? static_cast<u8>((byte & 0x0Fu) | (static_cast<u32>(nibble) << 4))
                            : static_cast<u8>((byte & 0xF0u) | nibble);
        break;
    }
    }
}

} // namespace

u32 gs_block_number(GsPsm psm, u32 x, u32 y, u32 bp, u32 bw)
{
    const u32 page_width = gs_page_width(psm);
    const u32 pages_per_row = (bw * 64 + page_width - 1) / page_width;
    const u32 page = (y / gs_page_height(psm)) * (pages_per_row == 0 ? 1 : pages_per_row) + x / page_width;
    const u32 block_x = (x % page_width) / gs_block_width(psm);
    const u32 block_y = (y % gs_page_height(psm)) / gs_block_height(psm);
    const bool wide = psm == GsPsm::Ct32 || psm == GsPsm::T8;
    const u32 block = wide ? kBlocks32[block_y][block_x] : kBlocks16[block_y][block_x];
    return bp + page * kGsPageBlocks + block;
}

u32 gs_unit_in_block(GsPsm psm, u32 x, u32 y)
{
    switch (psm)
    {
    case GsPsm::Ct32: return kColumn32[y & 1][x & 7] + 16u * ((y >> 1) & 3u);
    case GsPsm::Ct16: return kColumn16[y & 1][x & 15] + 32u * ((y >> 1) & 3u);
    case GsPsm::T8:
    {
        u32 unit = kColumn8[y & 3][x & 15];
        if ((y & 4) != 0)
        {
            unit ^= 96u;
        }
        return unit + 128u * ((y >> 3) & 1u);
    }
    case GsPsm::T4:
    {
        u32 unit = kColumn4[y & 3][x & 31];
        if ((y & 4) != 0)
        {
            unit ^= 192u;
        }
        return unit + 256u * ((y >> 3) & 1u);
    }
    }

    return 0;
}

bool read_gs_pixel(std::span<const u8> memory, GsPsm psm, u32 bp, u32 bw, u32 x, u32 y, u32& value)
{
    usize unit = 0;
    if (!locate(memory.size(), psm, bp, bw, x, y, unit))
    {
        return false;
    }

    // A memory image's units are its own texels, in the order the unit index counts them.
    value = linear_texel(memory, psm, unit);
    return true;
}

bool write_gs_pixel(std::span<u8> memory, GsPsm psm, u32 bp, u32 bw, u32 x, u32 y, u32 value)
{
    usize unit = 0;
    if (!locate(memory.size(), psm, bp, bw, x, y, unit))
    {
        return false;
    }

    set_linear_texel(memory, psm, unit, value);
    return true;
}

bool decode_level(std::span<const u8> memory, GsPsm psm, u32 bp, u32 bw, u32 width, u32 height, std::span<u8> out)
{
    if (out.size() < linear_bytes(psm, width, height))
    {
        return false;
    }

    for (u32 y = 0; y < height; ++y)
    {
        for (u32 x = 0; x < width; ++x)
        {
            u32 value = 0;
            if (!read_gs_pixel(memory, psm, bp, bw, x, y, value))
            {
                return false;
            }
            set_linear_texel(out, psm, static_cast<usize>(y) * width + x, value);
        }
    }

    return true;
}

bool encode_level(std::span<const u8> texels, GsPsm psm, u32 bp, u32 bw, u32 width, u32 height, std::span<u8> memory)
{
    if (texels.size() < linear_bytes(psm, width, height))
    {
        return false;
    }

    for (u32 y = 0; y < height; ++y)
    {
        for (u32 x = 0; x < width; ++x)
        {
            const u32 value = linear_texel(texels, psm, static_cast<usize>(y) * width + x);
            if (!write_gs_pixel(memory, psm, bp, bw, x, y, value))
            {
                return false;
            }
        }
    }

    return true;
}

} // namespace ember::assets::decode
