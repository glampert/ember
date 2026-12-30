// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: pixels.hpp
// Brief: Frame buffer pixels as a LOCAL->HOST transfer returns them, converted to RGB8 for
//        captures. Host-safe and pure.
//
// The transfer undoes VRAM's swizzle, so rows arrive linear: PSMCT32 as R, G, B, A bytes, PSMCT16
// and PSMCT16S (the same bits, only arranged differently in VRAM) as little-endian u16 with R in
// bits 0-4, G 5-9, B 10-14 and A in 15. Five-bit channels expand by repeating their top bits, so
// 31 becomes 255 (gs-renderer.md's capture pixel model).
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::gfx::gs
{

constexpr u8 expand_5_bits(u32 value)
{
    return static_cast<u8>(((value & 31u) << 3) | ((value & 31u) >> 2));
}

constexpr u32 bytes_per_pixel(Psm psm)
{
    return psm == Psm::Ct32 ? 4u : 2u;
}

// Any storage format's bits a pixel (the 24-bit and high-bit indexed ones in their 32-bit words).
constexpr u32 bits_per_pixel(Psm psm)
{
    switch (psm)
    {
    case Psm::Ct16:
    case Psm::Ct16S:
    case Psm::Z16:
    case Psm::Z16S: return 16;
    case Psm::T8: return 8;
    case Psm::T4: return 4;
    default: return 32;
    }
}

// `pixels` pixels of `psm` (PSMCT32, PSMCT16 or PSMCT16S) to RGB8.
inline void pixels_to_rgb8(Psm psm, std::span<const u8> in, std::span<u8> out, u32 pixels)
{
    EMBER_ASSERT(psm == Psm::Ct32 || psm == Psm::Ct16 || psm == Psm::Ct16S);
    EMBER_ASSERT(in.size() >= static_cast<usize>(pixels) * bytes_per_pixel(psm) &&
                 out.size() >= static_cast<usize>(pixels) * 3);

    if (psm == Psm::Ct32)
    {
        for (u32 i = 0; i < pixels; ++i)
        {
            out[i * 3 + 0] = in[i * 4 + 0];
            out[i * 3 + 1] = in[i * 4 + 1];
            out[i * 3 + 2] = in[i * 4 + 2];
        }
        return;
    }

    for (u32 i = 0; i < pixels; ++i)
    {
        const u32 pixel = static_cast<u32>(in[i * 2]) | (static_cast<u32>(in[i * 2 + 1]) << 8);
        out[i * 3 + 0] = expand_5_bits(pixel);
        out[i * 3 + 1] = expand_5_bits(pixel >> 5);
        out[i * 3 + 2] = expand_5_bits(pixel >> 10);
    }
}

} // namespace ember::gfx::gs
