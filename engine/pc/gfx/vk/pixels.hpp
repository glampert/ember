// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: pixels.hpp
// Brief: CPU pixel conversions for the PC backend: captures (RGBA8 to RGB8) and PS2 palettes
//        (a GS CLUT in CSM1 order with alpha 0x80 opaque, to a linear RGBA8 palette). Pure, so the
//        host tests check them.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::gfx::vk
{

// The CSM1 CLUT order of an 8-bit palette swaps bits 3 and 4 of the index (GS manual, CSM1), the
// same mapping as gs::csm1_index on PS2. It is its own inverse.
constexpr u32 csm1_index(u32 index)
{
    return (index & ~0x18u) | ((index & 0x08u) << 1) | ((index & 0x10u) >> 1);
}

// GS alpha (0x80 is opaque) to UNORM alpha (0xFF is opaque).
constexpr u32 gs_alpha_to_unorm(u32 alpha)
{
    const u32 doubled = alpha * 2;
    return doubled > 0xFF ? 0xFF : doubled;
}

// Drops alpha: `rgb` holds rgb.size() / 3 pixels, `rgba` at least as many.
inline void rgba8_to_rgb8(std::span<const u8> rgba, std::span<u8> rgb)
{
    const usize pixels = rgb.size() / 3;
    EMBER_ASSERT(rgba.size() >= pixels * 4);

    for (usize i = 0; i < pixels; ++i)
    {
        rgb[i * 3 + 0] = rgba[i * 4 + 0];
        rgb[i * 3 + 1] = rgba[i * 4 + 1];
        rgb[i * 3 + 2] = rgba[i * 4 + 2];
    }
}

// A 256-colour GS CLUT (R in the low byte, CSM1 order, alpha 0x80) to a linear RGBA8 palette in the
// same packing, which is VK_FORMAT_R8G8B8A8_UNORM's byte order on a little-endian host.
inline void gs_palette_to_rgba8(std::span<const u32> clut, std::span<u32> rgba)
{
    EMBER_ASSERT(clut.size() == 256 && rgba.size() == 256);

    for (u32 i = 0; i < 256; ++i)
    {
        const u32 colour = clut[csm1_index(i)];
        rgba[i] = (colour & 0x00FFFFFFu) | (gs_alpha_to_unorm(colour >> 24) << 24);
    }
}

} // namespace ember::gfx::vk
