// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: gs_swizzle.hpp
// Brief: The GS's local memory addressing (streaming.md §4, D-69), host-safe and on both
//        platforms: where a pixel of a PSMCT32, PSMCT16, PSMT8 or PSMT4 buffer lies in a run of
//        256-byte blocks, and levels decoded from such a memory image to linear texels and back.
//        The PC's loader decodes cooked textures with it; tests compare it with what a GS stores.
//
// The same model as tools/crates/ember-gs (Rust), both ported from doom3-bfg-ps2's gs_memory.cpp
// (docs/reuse.md); they share test vectors, and GsSwizzle.MatchesTheGs (PS2) reads images the GS
// stored back and compares them with this.
//
// Linear texels are as an IMAGE transfer carries them: row-major, PSMCT32 four bytes a texel and
// PSMCT16 two (little-endian), PSMT8 a byte, PSMT4 two texels a byte (the even one in the low
// nibble). A memory image is blocks from block 0; a buffer's base `bp` is a block within it.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

#include <span>

namespace ember::assets::decode
{

// GS PSM codes, as TEX0 and BITBLTBUF write them.
enum class GsPsm : u8
{
    Ct32 = 0x00,
    Ct16 = 0x02,
    T8 = 0x13,
    T4 = 0x14,
};

constexpr u32 kGsBlockBytes = 256;
constexpr u32 kGsPageBlocks = 32;

constexpr u32 gs_bits_per_pixel(GsPsm psm)
{
    return psm == GsPsm::Ct32 ? 32 : psm == GsPsm::Ct16 ? 16 : psm == GsPsm::T8 ? 8 : 4;
}

constexpr u32 gs_page_width(GsPsm psm)
{
    return psm == GsPsm::Ct32 || psm == GsPsm::Ct16 ? 64 : 128;
}

constexpr u32 gs_page_height(GsPsm psm)
{
    return psm == GsPsm::Ct32 ? 32 : psm == GsPsm::T4 ? 128 : 64;
}

constexpr u32 gs_block_width(GsPsm psm)
{
    return psm == GsPsm::Ct32 ? 8 : psm == GsPsm::T4 ? 32 : 16;
}

constexpr u32 gs_block_height(GsPsm psm)
{
    return psm == GsPsm::Ct32 || psm == GsPsm::Ct16 ? 8 : 16;
}

// The block holding pixel (x, y) of a buffer at block `bp` that is `bw` x 64 pixels wide.
u32 gs_block_number(GsPsm psm, u32 x, u32 y, u32 bp, u32 bw);

// The pixel's unit within its block: a word, halfword, byte or nibble.
u32 gs_unit_in_block(GsPsm psm, u32 x, u32 y);

// A CLUT entry's slot in CSM1 order: in every 32 entries the two middle groups of 8 swap (bits 3
// and 4 of the index). Its own inverse; ember-gs's csm1.
constexpr u32 gs_csm1_index(u32 index)
{
    return (index & ~0x18u) | ((index & 0x08u) << 1) | ((index & 0x10u) >> 1);
}

// One pixel of `memory`. False when its address lies outside the run (or bw is 0).
bool read_gs_pixel(std::span<const u8> memory, GsPsm psm, u32 bp, u32 bw, u32 x, u32 y, u32& value);
bool write_gs_pixel(std::span<u8> memory, GsPsm psm, u32 bp, u32 bw, u32 x, u32 y, u32 value);

// The bytes `width` x `height` linear texels take (PSMT4 rounds up to whole bytes).
constexpr usize linear_bytes(GsPsm psm, u32 width, u32 height)
{
    return (static_cast<usize>(width) * height * gs_bits_per_pixel(psm) + 7) / 8;
}

// A level of `width` x `height` at bp/bw: from the memory image to linear texels, or back. False,
// with `out` partly written, when a pixel lies outside the image or `out` is too small.
bool decode_level(std::span<const u8> memory, GsPsm psm, u32 bp, u32 bw, u32 width, u32 height, std::span<u8> out);
bool encode_level(std::span<const u8> texels, GsPsm psm, u32 bp, u32 bw, u32 width, u32 height, std::span<u8> memory);

} // namespace ember::assets::decode
