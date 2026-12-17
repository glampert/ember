// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: font_tests.cpp
// Brief: The baked debug font against its source's bitmaps, and the sprites Canvas::text lays
//        out (no GPU).
// ================================================================================================

#include "ember/engine/renderer/renderer.hpp"
#include "ember/engine/test/test.hpp"

#include "font/debug_font.font.hpp"

using namespace ember;
using namespace ember::renderer;

namespace
{

// Static: a Canvas holds a frame's worth of sprites.
static Canvas s_canvas;

// Rows of ter-u16b.bdf (BBX 8 16 0 -4, ascent 12: row 0 is the cell's top), column 0 in bit 7.
struct Glyph
{
    char code;
    u8 rows[16];
};

constexpr Glyph kGlyphs[] = {
    { 'A', { 0x00, 0x00, 0x7C, 0xC6, 0xC6, 0xC6, 0xC6, 0xFE, 0xC6, 0xC6, 0xC6, 0xC6, 0x00, 0x00, 0x00, 0x00 } },
    { '!', { 0x00, 0x00, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x00, 0x18, 0x18, 0x00, 0x00, 0x00, 0x00 } },
    { 'I', { 0x00, 0x00, 0x3C, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00, 0x00, 0x00, 0x00 } },
};

bool lit(const Glyph& glyph, s32 x, s32 y)
{
    if (x < 0 || y < 0 || x >= 8 || y >= 16)
    {
        return false;
    }
    return (glyph.rows[y] & (0x80u >> x)) != 0;
}

// The atlas texel of `glyph`'s cell at (x, y).
u8 texel(const FontImage& font, char glyph, u32 x, u32 y)
{
    const u32 cell = static_cast<u32>(glyph) - font.first_glyph;
    const u32 x0 = (cell % font.columns) * font.cell_width;
    const u32 y0 = (cell / font.columns) * font.cell_height;
    return font.indices[(y0 + y) * font.atlas_width + x0 + x];
}

constexpr FontId kFont{ 0 };

void use_debug_font()
{
    s_canvas.reset();
    s_canvas.set_font(kFont, {}, {}, &font::kDebugFont);
}

} // namespace

EMBER_TEST(Font, DebugFontIsTerminusWithAShadow)
{
    const FontImage& font = font::kDebugFont;
    EMBER_CHECK_EQ(font.cell_width, 9u); // 8 x 16, plus the shadow's pixel both ways
    EMBER_CHECK_EQ(font.cell_height, 17u);
    EMBER_CHECK_EQ(font.advance, 8u);
    EMBER_CHECK_EQ(font.line_height, 16u);
    EMBER_CHECK_EQ(font.first_glyph, 0x20u);
    EMBER_CHECK_EQ(font.glyph_count, 95u);
    EMBER_CHECK(font.shadow);

    // 14 columns of 9 fit 128 wide; 16 would need 256.
    EMBER_CHECK_EQ(font.columns, 14u);
    EMBER_CHECK_EQ(font.atlas_width, 128u);
    EMBER_CHECK_EQ(font.atlas_height, 128u);
    EMBER_CHECK_EQ(font.indices.size(), 128u * 128u);
}

EMBER_TEST(Font, AtlasMatchesTheSourceBitmaps)
{
    const FontImage& font = font::kDebugFont;

    // Every texel of each cell: the glyph where its bit is set, else the shadow where the bit up
    // and to the left is, else transparent.
    for (const Glyph& glyph : kGlyphs)
    {
        u32 wrong = 0;
        for (u32 y = 0; y < font.cell_height; ++y)
        {
            for (u32 x = 0; x < font.cell_width; ++x)
            {
                const s32 sx = static_cast<s32>(x);
                const s32 sy = static_cast<s32>(y);
                const u8 want = lit(glyph, sx, sy) ? 1 : (lit(glyph, sx - 1, sy - 1) ? 2 : 0);
                wrong += texel(font, glyph.code, x, y) != want ? 1u : 0u;
            }
        }
        EMBER_CHECK_EQ(wrong, 0u);
    }

    // The palette: 0 transparent, 1 white, 2 black, both opaque in the GS scale.
    EMBER_CHECK_EQ(font.palette[0].a, 0u);
    EMBER_CHECK(font.palette[1].r == 255 && font.palette[1].g == 255 && font.palette[1].b == 255);
    EMBER_CHECK_EQ(font.palette[1].a, 0x80u);
    EMBER_CHECK(font.palette[2].r == 0 && font.palette[2].g == 0 && font.palette[2].b == 0);
    EMBER_CHECK_EQ(font.palette[2].a, 0x80u);
}

EMBER_TEST(Font, TextIsASpritePerGlyph)
{
    use_debug_font();
    const FontImage& font = font::kDebugFont;

    // Spaces move the pen and draw nothing.
    const Vec2 pen = s_canvas.text(kFont, { 10.0f, 20.0f }, Color::opaque(1, 2, 3), 1, "A! I");
    EMBER_CHECK_EQ(pen.x, 10.0f + 4.0f * 8.0f);
    EMBER_CHECK_EQ(pen.y, 20.0f);

    const auto sprites = s_canvas.sprites();
    EMBER_REQUIRE(sprites.size() == 3);
    EMBER_CHECK_EQ(sprites[0].dst.x, 10.0f);
    EMBER_CHECK_EQ(sprites[1].dst.x, 18.0f);
    EMBER_CHECK_EQ(sprites[2].dst.x, 34.0f);
    EMBER_CHECK_EQ(sprites[0].dst.y, 20.0f);
    EMBER_CHECK_EQ(sprites[0].dst.width, 9.0f);
    EMBER_CHECK_EQ(sprites[0].dst.height, 17.0f);
    EMBER_CHECK_EQ(sprites[0].color.g, 2u);

    // 'A' is glyph 33: column 5, row 2. The uv stops 1/16 texel short of the next cell.
    EMBER_CHECK_EQ(sprites[0].uv.x, 45.0f);
    EMBER_CHECK_EQ(sprites[0].uv.y, 34.0f);
    EMBER_CHECK_NEAR(sprites[0].uv.width, 9.0f - 1.0f / 16.0f, 0.0001f);
    EMBER_CHECK_NEAR(sprites[0].uv.height, 17.0f - 1.0f / 16.0f, 0.0001f);
    EMBER_CHECK_EQ(font.columns, 14u);
}

EMBER_TEST(Font, TextScalesBreaksLinesAndReplacesUnknownGlyphs)
{
    use_debug_font();

    // Scale 2, a newline, and two characters the font lacks drawing as '?'.
    const Vec2 pen = s_canvas.text(kFont, { 0.0f, 0.0f }, Color::opaque(255, 255, 255), 2, "%s\n%c%c", "AB", 0x01,
                                   static_cast<char>(0xE9));
    EMBER_CHECK_EQ(pen.x, 2.0f * 2.0f * 8.0f);
    EMBER_CHECK_EQ(pen.y, 32.0f);

    const auto sprites = s_canvas.sprites();
    EMBER_REQUIRE(sprites.size() == 4);
    EMBER_CHECK_EQ(sprites[1].dst.x, 16.0f);
    EMBER_CHECK_EQ(sprites[1].dst.width, 18.0f);
    EMBER_CHECK_EQ(sprites[2].dst.x, 0.0f);
    EMBER_CHECK_EQ(sprites[2].dst.y, 32.0f);

    // '?' is glyph 31: column 3, row 2.
    EMBER_CHECK_EQ(sprites[2].uv.x, 27.0f);
    EMBER_CHECK_EQ(sprites[2].uv.y, 34.0f);
    EMBER_CHECK_EQ(sprites[3].uv.x, 27.0f);

    // The size of the longest line by the lines.
    const Vec2 size = s_canvas.text_size(kFont, 2, "ABC\nD");
    EMBER_CHECK_EQ(size.x, 48.0f);
    EMBER_CHECK_EQ(size.y, 64.0f);
}
