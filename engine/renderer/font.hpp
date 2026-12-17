// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: font.hpp
// Brief: A bitmap font baked at build time (tools/crates/ember-font, cmake/EmberFont.cmake): its
//        printable ASCII glyphs in an Indexed8 atlas, ready to upload, with a palette and the
//        metrics Canvas::text lays glyphs out by. Renderer::create_font makes a texture and a
//        palette of it.
//
//   ember_add_font(my-game NAME Spleen8x16 FONT assets/fonts/spleen/spleen-8x16.bdf SHADOW)
//   #include "font/spleen8x16.font.hpp"
//   const FontId font = renderer.create_font(ember::font::kSpleen8x16);
// ================================================================================================
#pragma once

#include "ember/engine/renderer/types.hpp"

#include <span>

namespace ember::renderer
{

struct FontImage
{
    const char* name = nullptr;
    u16 atlas_width = 0; // a power of two, at least 128 (an Indexed8 texture)
    u16 atlas_height = 0;
    u16 cell_width = 0; // a glyph's cell in the atlas (the shadow's pixel included)
    u16 cell_height = 0;
    u16 advance = 0;     // how far the pen moves for a glyph
    u16 line_height = 0; // and for a line
    u16 first_glyph = 0; // the glyph of cell 0 (0x20, space)
    u16 glyph_count = 0;
    u16 columns = 0;     // cells a row of the atlas
    bool shadow = false; // palette index 2: a black copy one pixel right and down
    std::span<const u8> indices;
    const PaletteColor* palette = nullptr; // kPaletteColors, GS scale: 0 transparent, 1 the glyph
};

} // namespace ember::renderer
