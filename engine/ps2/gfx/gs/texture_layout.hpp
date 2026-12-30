// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: texture_layout.hpp
// Brief: Where a texture lies in GS memory (host-safe): its buffer width (TBW), its TW/TH, and the
//        blocks it takes from a block-aligned base, measured from its far corner (gs-renderer.md:
//        never w * h * bpp / 8192), for the four texture formats: PSMCT32, PSMCT16, PSMT8, PSMT4
//        (rendering.md §1.5).
//
// A page is 32 blocks of 256 bytes. PSMCT32's is 64 x 32 pixels in blocks of 8 x 8, PSMT8's 128 x 64
// in blocks of 16 x 16; both number their 8 x 4 blocks in one interleaved order. PSMCT16's page is
// 64 x 64 in blocks of 16 x 8, PSMT4's 128 x 128 in blocks of 32 x 16; both number their 4 x 8
// blocks in another (GS User's Manual, "Memory arrangement"; assets/decode/gs_swizzle.cpp holds
// the same tables, checked against the GS). Each order grows with both coordinates, so an image's
// highest block is the one under its far corner. A texel's block address is the base plus that
// number, so an image placed at any block-aligned base takes [base, base + footprint).
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"
#include "ember/engine/types.hpp"

namespace ember::gfx::gs
{

// The block numbers of a PSMCT32 or PSMT8 page, by block row and column.
constexpr u8 kPageBlockOrder[4][8] = {
    { 0, 1, 4, 5, 16, 17, 20, 21 },
    { 2, 3, 6, 7, 18, 19, 22, 23 },
    { 8, 9, 12, 13, 24, 25, 28, 29 },
    { 10, 11, 14, 15, 26, 27, 30, 31 },
};

// The block numbers of a PSMCT16 or PSMT4 page, by block row and column.
constexpr u8 kPageBlockOrder16[8][4] = {
    { 0, 2, 8, 10 },    { 1, 3, 9, 11 },    { 4, 6, 12, 14 },   { 5, 7, 13, 15 },
    { 16, 18, 24, 26 }, { 17, 19, 25, 27 }, { 20, 22, 28, 30 }, { 21, 23, 29, 31 },
};

struct PageShape
{
    u32 page_width;
    u32 page_height;
    u32 block_width;
    u32 block_height;
};

constexpr PageShape page_shape(Psm psm)
{
    switch (psm)
    {
    case Psm::Ct16: return { 64, 64, 16, 8 };
    case Psm::T8: return { 128, 64, 16, 16 };
    case Psm::T4: return { 128, 128, 32, 16 };
    default: EMBER_ASSERT(psm == Psm::Ct32); return { 64, 32, 8, 8 };
    }
}

constexpr bool is_indexed_psm(Psm psm)
{
    return psm == Psm::T8 || psm == Psm::T4;
}

constexpr u32 texture_bits_per_pixel(Psm psm)
{
    switch (psm)
    {
    case Psm::Ct16: return 16;
    case Psm::T8: return 8;
    case Psm::T4: return 4;
    default: return 32;
    }
}

constexpr bool is_power_of_two(u32 value)
{
    return value != 0 && (value & (value - 1)) == 0;
}

constexpr u32 log2_of(u32 value)
{
    u32 bits = 0;
    while (value > 1)
    {
        value >>= 1;
        ++bits;
    }
    return bits;
}

// TBW in 64 texels: the image's width, at least one unit, and even for PSMT8 and PSMT4.
constexpr u32 texture_buffer_width(Psm psm, u32 width)
{
    const u32 units = width < 64 ? 1 : (width + 63) / 64;
    return is_indexed_psm(psm) ? (units + 1) & ~1u : units;
}

// The blocks a width x height image of `psm` takes from a block-aligned base: its far corner's
// block, plus one.
constexpr u32 texture_footprint_blocks(Psm psm, u32 width, u32 height)
{
    EMBER_ASSERT(width >= 1 && height >= 1);
    const PageShape shape = page_shape(psm);

    const u32 buffer_width = texture_buffer_width(psm, width) * 64;
    const u32 pages_across = (buffer_width + shape.page_width - 1) / shape.page_width;

    const u32 x = width - 1;
    const u32 y = height - 1;
    const u32 page = (y / shape.page_height) * pages_across + x / shape.page_width;
    const u32 block_x = (x % shape.page_width) / shape.block_width;
    const u32 block_y = (y % shape.page_height) / shape.block_height;
    const bool narrow = psm == Psm::Ct16 || psm == Psm::T4;
    const u32 block = narrow ? kPageBlockOrder16[block_y][block_x] : kPageBlockOrder[block_y][block_x];
    return page * kBlocksPerPage + block + 1;
}

// The qwords of an image's IMAGE transfer: what its upload REFs from EE memory.
constexpr u32 texture_qwords(Psm psm, u32 width, u32 height)
{
    return width * height * texture_bits_per_pixel(psm) / 128;
}

} // namespace ember::gfx::gs
