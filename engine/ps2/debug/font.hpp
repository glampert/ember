// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: font.hpp
// Brief: The debug screen's 8x8 font (font.cpp, from ps2sdk under its own licence): the printable
//        ASCII glyphs, a byte per row, MSB the leftmost pixel.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::debug::detail
{

constexpr u32 kFontFirstGlyph = 0x20; // ' '
constexpr u32 kFontGlyphCount = 0x7F - kFontFirstGlyph;
constexpr u32 kFontGlyphSize = 8;

extern const u8 kFont8x8[kFontGlyphCount][kFontGlyphSize];

} // namespace ember::debug::detail
