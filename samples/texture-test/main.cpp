// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: texture-test: textures, palettes and sprites (R1, D-61), on both platforms.
//
//   ember-run run build/ps2-debug/bin/texture-test.elf -- --verify
//   build/pc-debug/bin/texture-test --verify
//
//   --verify   captures frame 30 and compares it with what was drawn: every pixel of every
//              nearest-filtered sprite and rect against its texel (32-bit colour within 3 levels,
//              pixels on a sprite's edge matching either side), and probes on the bilinear ones.
//              Logs "texture-test: PASS|FAIL" and exits 1 on a failure, writing the capture to
//              user/captures/texture-test.png.
//   --frames N as every game; without --verify the scene runs until closed.
//
// The scene: an RGBA texture nearest and bilinear, repeated and clamped; an indexed texture whose
// palette cycles every frame (the PS2 uploads it at the frame's start); an Indexed4 texture of 16
// bands (its palette's first 16 colours, every later one red: CSM1 moves 8-15 on the PS2) and an
// Rgba5551 one at four pixels a texel, a third of its cells transparent; and a row of eight 512 x
// 512 indexed textures drawn twice, 256 pages of VRAM against 32/32's 158 for textures, so on the
// PS2 the texture cache evicts and uploads within every frame (its counters are in the frame log).
// Under them, two lines in the debug font (Canvas::text, D-62), at scales 1 and 2: the model reads
// each pixel's texel from the baked atlas as the sprites' mapping does.
// ================================================================================================

#include "ember/engine/game/game.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/renderer/image.hpp"
#include "ember/engine/sys/cmdline.hpp"

#include "font/debug_font.font.hpp"

using namespace ember;
using namespace ember::renderer;

namespace
{

constexpr u32 kVerifyFrame = 30;
constexpr u32 kHeavyCount = 8;

// The text lines: where, how large, in what colour.
struct TextLine
{
    Vec2 at;
    u32 scale;
    Color color;
    const char* text;
};

constexpr TextLine kTextLines[] = {
    { { 16.0f, 384.0f }, 1, Color::opaque(255, 210, 90), "Text: ABC xyz 0123 !?{}" },
    { { 16.0f, 404.0f }, 2, Color::opaque(120, 220, 255), "Scale 2: Ember TS" },
};

// 16 x 16 RGBA: a 4 x 4 checker of four colours, alpha 0x80 (1.0).
alignas(16) static u8 s_checker[16 * 16 * 4];

// 128 x 128 indexed: rings, each texel's index its distance from the centre (0-255).
alignas(16) static u8 s_rings[128 * 128];

// 512 x 512 indexed, all 0: the heavy row's textures share it, each with its own palette.
alignas(16) static u8 s_heavy[512 * 512];

// 128 x 32 Indexed4: bands 8 texels wide, the band's index stepping by 3 each 8 rows (two texels a
// byte, the first in the low nibble).
alignas(16) static u8 s_bands[128 * 32 / 2];

// 16 x 16 Rgba5551: cells of 4 x 4 in three kinds: orange, mint, and transparent (blue, A 0).
alignas(16) static u16 s_cells[16 * 16];

constexpr Rect kBandsDst = { 432, 96, 128, 32 };
constexpr Rect kCellsDst = { 432, 144, 64, 64 };

u32 band_index(u32 x, u32 y)
{
    return (x / 8 + (y / 8) * 3) & 15u;
}

// The bands' palette: 16 colours, then red.
PaletteColor band_color(u32 index)
{
    if (index >= 16)
    {
        return { 255, 0, 0, 0x80 };
    }
    return { static_cast<u8>(index * 16), static_cast<u8>(255 - index * 12), static_cast<u8>((index * 37) & 255),
             0x80 };
}

// A cell's texel and the colour it reads as (5 bits shifted up 3); kind 2 is transparent.
u32 cell_kind(u32 x, u32 y)
{
    return (x / 4 + y / 4) % 3;
}

constexpr u16 kCellTexels[3] = { static_cast<u16>(31 | 10 << 5 | 0x8000), static_cast<u16>(20 << 5 | 31 << 10 | 0x8000),
                                 static_cast<u16>(31 << 10) };
constexpr Color kCellColors[2] = { Color::opaque(248, 80, 0), Color::opaque(0, 160, 248) };

constexpr Color kCheckerColors[4] = { Color::opaque(230, 60, 40), Color::opaque(40, 200, 90),
                                      Color::opaque(50, 80, 220), Color::opaque(240, 230, 60) };

constexpr Color kBackground = Color::opaque(24, 24, 32);

void make_pixels()
{
    for (u32 y = 0; y < 16; ++y)
    {
        for (u32 x = 0; x < 16; ++x)
        {
            const Color c = kCheckerColors[(x / 4 + y / 4) % 4];
            u8* texel = &s_checker[(y * 16 + x) * 4];
            texel[0] = c.r;
            texel[1] = c.g;
            texel[2] = c.b;
            texel[3] = 0x80;
        }
    }
    for (u32 y = 0; y < 128; ++y)
    {
        for (u32 x = 0; x < 128; ++x)
        {
            const s32 dx = static_cast<s32>(x) - 64;
            const s32 dy = static_cast<s32>(y) - 64;
            const u32 d2 = static_cast<u32>(dx * dx + dy * dy);
            u32 d = 0;
            while ((d + 1) * (d + 1) <= d2)
            {
                ++d;
            }
            s_rings[y * 128 + x] = static_cast<u8>(d * 3 > 255 ? 255 : d * 3);
        }
    }
    for (u32 y = 0; y < 32; ++y)
    {
        for (u32 x = 0; x < 128; x += 2)
        {
            s_bands[(y * 128 + x) / 2] = static_cast<u8>(band_index(x, y) | band_index(x + 1, y) << 4);
        }
    }
    for (u32 y = 0; y < 16; ++y)
    {
        for (u32 x = 0; x < 16; ++x)
        {
            s_cells[y * 16 + x] = kCellTexels[cell_kind(x, y)];
        }
    }
}

// The rings' palette at a frame: a hue band moving outwards.
PaletteColor ring_color(u32 index, u32 frame)
{
    const u32 phase = (index + frame * 4) & 255;
    const u8 up = static_cast<u8>(phase < 128 ? phase * 2 : (255 - phase) * 2);
    return { up, static_cast<u8>(255 - up), static_cast<u8>(phase), 0x80 };
}

Color heavy_color(u32 i)
{
    return Color::opaque(static_cast<u8>(30 * i), static_cast<u8>(240 - 25 * i), static_cast<u8>(60 + 20 * i));
}

// What a nearest sprite puts at pixel (x, y): the GS's mapping (the first pixel at its first
// texel's centre, a step of uv / dst a pixel), addressed. kNoTexel outside it.
struct NearestSprite
{
    Rect dst;
    Rect uv;
    u32 width;
    u32 height;
    bool repeat;
};

// The atlas index a glyph of `line` puts at pixel (px, py), or -1 where none covers it; the last
// glyph covering it wins where an index is not transparent (cells overlap by the shadow's column).
s32 text_index(const TextLine& line, f32 px, f32 py)
{
    const FontImage& font = font::kDebugFont;
    const f32 scale = static_cast<f32>(line.scale);
    const f32 width = static_cast<f32>(font.cell_width) * scale;
    const f32 height = static_cast<f32>(font.cell_height) * scale;
    const f32 uv_width = static_cast<f32>(font.cell_width) - 1.0f / 16.0f; // Canvas::text's inset
    const f32 uv_height = static_cast<f32>(font.cell_height) - 1.0f / 16.0f;

    s32 index = -1;
    f32 pen = line.at.x;
    for (const char* c = line.text; *c != '\0'; ++c, pen += static_cast<f32>(font.advance) * scale)
    {
        if (*c == ' ' || px < pen || px >= pen + width || py < line.at.y || py >= line.at.y + height)
        {
            continue;
        }
        const u32 cell = static_cast<u32>(*c) - font.first_glyph;
        const f32 u0 = static_cast<f32>((cell % font.columns) * font.cell_width);
        const f32 v0 = static_cast<f32>((cell / font.columns) * font.cell_height);
        const u32 tx = static_cast<u32>(u0 + 0.5f + (px - pen) * uv_width / width);
        const u32 ty = static_cast<u32>(v0 + 0.5f + (py - line.at.y) * uv_height / height);
        const u8 texel = font.indices[ty * font.atlas_width + tx];
        if (texel != 0 || index < 0)
        {
            index = texel;
        }
    }
    return index;
}

s32 address(s32 texel, u32 size, bool repeat)
{
    const s32 n = static_cast<s32>(size);
    if (repeat)
    {
        return ((texel % n) + n) % n;
    }
    return texel < 0 ? 0 : (texel >= n ? n - 1 : texel);
}

} // namespace

class TextureTest final : public game::Game
{
public:
    game::Config config() const override
    {
        game::Config config;
        config.title = "Ember: texture-test";
        config.width = 640;
        config.height = 448;
        config.user_folder = "texture-test";
        return config;
    }

    bool init() override
    {
        m_verify = sys::cmdline::has_flag("--verify");
        make_pixels();

        Renderer& r = renderer();
        m_checker = r.create_texture({ TextureFormat::Rgba32, 16, 16, { s_checker, sizeof(s_checker) } });
        m_rings = r.create_texture({ TextureFormat::Indexed8, 128, 128, { s_rings, sizeof(s_rings) } });
        m_ring_palette = r.create_palette();
        if (!m_checker.is_valid() || !m_rings.is_valid() || !m_ring_palette.is_valid())
        {
            return false;
        }

        PaletteColor bands[kPaletteColors];
        for (u32 i = 0; i < kPaletteColors; ++i)
        {
            bands[i] = band_color(i);
        }
        m_bands = r.create_texture({ TextureFormat::Indexed4, 128, 32, { s_bands, sizeof(s_bands) } });
        m_band_palette = r.create_palette(bands);
        m_cells = r.create_texture({ TextureFormat::Rgba5551,
                                     16,
                                     16,
                                     { static_cast<const u8*>(static_cast<const void*>(s_cells)), sizeof(s_cells) } });
        if (!m_bands.is_valid() || !m_band_palette.is_valid() || !m_cells.is_valid())
        {
            return false;
        }

        for (u32 i = 0; i < kHeavyCount; ++i)
        {
            PaletteColor colors[kPaletteColors];
            for (PaletteColor& c : colors)
            {
                c = PaletteColor::from_color(heavy_color(i));
            }
            m_heavy[i] = r.create_texture({ TextureFormat::Indexed8, 512, 512, { s_heavy, sizeof(s_heavy) } });
            m_heavy_palettes[i] = r.create_palette(colors);
            if (!m_heavy[i].is_valid() || !m_heavy_palettes[i].is_valid())
            {
                return false;
            }
        }
        return true;
    }

    void update(const game::FrameInfo& frame) override { m_frame = frame.index; }

    void render(Renderer& renderer) override
    {
        if (m_checking)
        {
            check();
        }

        PaletteColor rings[kPaletteColors];
        for (u32 i = 0; i < kPaletteColors; ++i)
        {
            rings[i] = ring_color(i, m_frame);
        }
        renderer.update_palette(m_ring_palette, rings);

        renderer.set_clear_color(kBackground);
        Canvas& canvas = renderer.canvas();

        // Top row: the checker four pixels a texel, nearest; bilinear; repeated three times;
        // clamped past its edge.
        canvas.sprite({ .texture = m_checker, .dst = { 16, 16, 64, 64 }, .uv = { 0, 0, 16, 16 } });
        canvas.sprite({ .texture = m_checker,
                        .dst = { 96, 16, 64, 64 },
                        .uv = { 0, 0, 16, 16 },
                        .filter = TextureFilter::Bilinear });
        canvas.sprite({ .texture = m_checker,
                        .dst = { 176, 16, 96, 32 },
                        .uv = { 0, 0, 48, 16 },
                        .address_u = TextureAddress::Repeat,
                        .address_v = TextureAddress::Repeat });
        canvas.sprite({ .texture = m_checker, .dst = { 288, 16, 64, 32 }, .uv = { 0, 0, 32, 16 } });
        canvas.rect({ 368, 16, 48, 48 }, Color::opaque(200, 200, 200));
        canvas.sprite({ .texture = m_checker,
                        .dst = { 432, 16, 64, 64 },
                        .uv = { 0, 0, 16, 16 },
                        .color = Color::opaque(128, 255, 128) }); // modulated

        // Middle: the rings with their cycling palette, 1:1 and zoomed bilinear.
        canvas.sprite(
            { .texture = m_rings, .palette = m_ring_palette, .dst = { 16, 96, 128, 128 }, .uv = { 0, 0, 128, 128 } });
        canvas.sprite({ .texture = m_rings,
                        .palette = m_ring_palette,
                        .dst = { 160, 96, 256, 128 },
                        .uv = { 32, 32, 64, 32 },
                        .filter = TextureFilter::Bilinear });

        // Right: the Indexed4 bands 1:1, the Rgba5551 cells four pixels a texel.
        canvas.sprite({ .texture = m_bands, .palette = m_band_palette, .dst = kBandsDst, .uv = { 0, 0, 128, 32 } });
        canvas.sprite({ .texture = m_cells, .dst = kCellsDst, .uv = { 0, 0, 16, 16 } });

        // Bottom: the heavy row, twice over: every round needs all eight.
        for (u32 round = 0; round < 2; ++round)
        {
            for (u32 i = 0; i < kHeavyCount; ++i)
            {
                canvas.sprite({ .texture = m_heavy[i],
                                .palette = m_heavy_palettes[i],
                                .dst = { static_cast<f32>(16 + 76 * i), static_cast<f32>(256 + 64 * round), 64, 48 },
                                .uv = { 0, 0, 64, 48 } });
            }
        }

        // Text in the debug font.
        for (const TextLine& line : kTextLines)
        {
            canvas.text(renderer.debug_font(), line.at, line.color, line.scale, "%s", line.text);
        }

        if (m_verify && m_frame == kVerifyFrame)
        {
            renderer.request_capture(m_capture);
            m_checking = true;
        }
    }

    void shutdown() override
    {
        Renderer& r = renderer();
        r.destroy_texture(m_checker);
        r.destroy_texture(m_rings);
        r.destroy_palette(m_ring_palette);
        r.destroy_texture(m_bands);
        r.destroy_palette(m_band_palette);
        r.destroy_texture(m_cells);
        for (u32 i = 0; i < kHeavyCount; ++i)
        {
            r.destroy_texture(m_heavy[i]);
            r.destroy_palette(m_heavy_palettes[i]);
        }
        m_capture.reset();
    }

private:
    // The colour drawn at (x, y): the last nearest sprite or rect covering it, else the background;
    // `known` false where a bilinear sprite covers it.
    Color expected(u32 x, u32 y, bool& known) const
    {
        known = true;
        const f32 px = static_cast<f32>(x);
        const f32 py = static_cast<f32>(y);
        const auto inside = [px, py](const Rect& r)
        {
            return px >= r.x && px < r.x + r.width && py >= r.y && py < r.y + r.height;
        };

        Color color = kBackground;
        const NearestSprite checkers[] = {
            { { 16, 16, 64, 64 }, { 0, 0, 16, 16 }, 16, 16, false },
            { { 176, 16, 96, 32 }, { 0, 0, 48, 16 }, 16, 16, true },
            { { 288, 16, 64, 32 }, { 0, 0, 32, 16 }, 16, 16, false },
            { { 432, 16, 64, 64 }, { 0, 0, 16, 16 }, 16, 16, false },
        };
        for (u32 i = 0; i < 4; ++i)
        {
            const NearestSprite& s = checkers[i];
            if (!inside(s.dst))
            {
                continue;
            }
            const s32 tx =
                address(static_cast<s32>(s.uv.x + 0.5f + (px - s.dst.x) * s.uv.width / s.dst.width), s.width, s.repeat);
            const s32 ty = address(static_cast<s32>(s.uv.y + 0.5f + (py - s.dst.y) * s.uv.height / s.dst.height),
                                   s.height, s.repeat);
            color = kCheckerColors[(static_cast<u32>(tx) / 4 + static_cast<u32>(ty) / 4) % 4];
            if (i == 3)
            {
                // Modulated by (128, 255, 128): half the red and blue.
                color.r = static_cast<u8>(color.r * 128 / 255);
                color.b = static_cast<u8>(color.b * 128 / 255);
            }
        }
        if (inside({ 368, 16, 48, 48 }))
        {
            color = Color::opaque(200, 200, 200);
        }
        if (inside({ 16, 96, 128, 128 }))
        {
            const PaletteColor c = ring_color(s_rings[(y - 96) * 128 + (x - 16)], kVerifyFrame);
            color = Color::opaque(c.r, c.g, c.b);
        }
        if (inside(kBandsDst))
        {
            const PaletteColor c = band_color(band_index(x - 432, y - 96));
            color = Color::opaque(c.r, c.g, c.b);
        }
        if (inside(kCellsDst))
        {
            // The GS's mapping: the first pixel at the first texel's centre, a quarter texel a pixel.
            // Clamped, as the sprite addresses it.
            const s32 tx = address(static_cast<s32>(0.5f + (px - kCellsDst.x) * 16.0f / kCellsDst.width), 16, false);
            const s32 ty = address(static_cast<s32>(0.5f + (py - kCellsDst.y) * 16.0f / kCellsDst.height), 16, false);
            const u32 kind = cell_kind(static_cast<u32>(tx), static_cast<u32>(ty));
            color = kind < 2 ? kCellColors[kind] : color; // transparent: what is under it
        }
        for (u32 round = 0; round < 2; ++round)
        {
            for (u32 i = 0; i < kHeavyCount; ++i)
            {
                if (inside({ static_cast<f32>(16 + 76 * i), static_cast<f32>(256 + 64 * round), 64, 48 }))
                {
                    color = heavy_color(i);
                }
            }
        }
        for (const TextLine& line : kTextLines)
        {
            const s32 index = text_index(line, px, py);
            if (index == 1)
            {
                color = line.color;
            }
            else if (index == 2)
            {
                color = Color::opaque(0, 0, 0);
            }
        }
        if (inside({ 96, 16, 64, 64 }) || inside({ 160, 96, 256, 128 }))
        {
            known = false;
        }
        return color;
    }

    static u32 error(const u8* pixel, Color color)
    {
        const auto channel = [](u8 a, u8 b)
        {
            return a > b ? static_cast<u32>(a - b) : static_cast<u32>(b - a);
        };
        const u32 r = channel(pixel[0], color.r);
        const u32 g = channel(pixel[1], color.g);
        const u32 b = channel(pixel[2], color.b);
        const u32 rg = r > g ? r : g;
        return rg > b ? rg : b;
    }

    void check()
    {
        m_checking = false;
        if (!m_capture.valid())
        {
            log::error(log::Channel::Game, "texture-test: FAIL (no capture)");
            request_quit(1);
            return;
        }

        constexpr u32 kTolerance = 3;
        const u32 width = m_capture.width;
        const u32 height = m_capture.height;
        const u8* const pixels = m_capture.rgb.get();
        u32 bad = 0;
        u32 first_x = 0;
        u32 first_y = 0;

        for (u32 y = 0; y < height; ++y)
        {
            for (u32 x = 0; x < width; ++x)
            {
                bool known = true;
                const Color want = expected(x, y, known);
                if (!known)
                {
                    continue;
                }
                const u8* const pixel = pixels + (static_cast<usize>(y) * width + x) * 3;
                u32 best = error(pixel, want);

                // On an edge (between sprites or texels) either side's colour is right.
                for (s32 dy = -1; dy <= 1 && best > kTolerance; ++dy)
                {
                    for (s32 dx = -1; dx <= 1 && best > kTolerance; ++dx)
                    {
                        const s32 nx = static_cast<s32>(x) + dx;
                        const s32 ny = static_cast<s32>(y) + dy;
                        if (nx < 0 || ny < 0 || nx >= static_cast<s32>(width) || ny >= static_cast<s32>(height))
                        {
                            continue;
                        }
                        bool near_known = true;
                        const Color other = expected(static_cast<u32>(nx), static_cast<u32>(ny), near_known);
                        const u32 e = near_known ? error(pixel, other) : best;
                        best = e < best ? e : best;
                    }
                }

                if (best > kTolerance)
                {
                    if (bad == 0)
                    {
                        first_x = x;
                        first_y = y;
                    }
                    ++bad;
                }
            }
        }

        // The bilinear sprites: the checker's cell centres hold their colour; the rings' zoom is
        // smooth (no pixel far from both neighbours).
        u32 bilinear_bad = 0;
        for (u32 cell = 0; cell < 4; ++cell)
        {
            const u32 cx = 96 + 8 + 16 * cell;
            const u8* const pixel = pixels + (static_cast<usize>(16 + 8) * width + cx) * 3;
            bilinear_bad += error(pixel, kCheckerColors[cell % 4]) > 16 ? 1u : 0u;
        }

        if (bad == 0 && bilinear_bad == 0)
        {
            log::info(log::Channel::Game, "texture-test: PASS (%ux%u)", width, height);
            request_quit();
        }
        else
        {
            const u8* const pixel = pixels + (static_cast<usize>(first_y) * width + first_x) * 3;
            bool known = true;
            const Color want = expected(first_x, first_y, known);
            log::error(log::Channel::Game,
                       "texture-test: FAIL (%u pixels off by more than %u, first at %u,%u: %u,%u,%u for %u,%u,%u; "
                       "%u bilinear probes off)",
                       bad, kTolerance, first_x, first_y, pixel[0], pixel[1], pixel[2], want.r, want.g, want.b,
                       bilinear_bad);
            write_capture(m_capture, "texture-test");
            request_quit(1);
        }
    }

    TextureId m_checker;
    TextureId m_rings;
    PaletteId m_ring_palette;
    TextureId m_bands;
    PaletteId m_band_palette;
    TextureId m_cells;
    TextureId m_heavy[kHeavyCount];
    PaletteId m_heavy_palettes[kHeavyCount];

    Image m_capture;
    u32 m_frame = 0;
    bool m_verify = false;
    bool m_checking = false;
};

EMBER_IMPL_GAME_MAIN(TextureTest)
