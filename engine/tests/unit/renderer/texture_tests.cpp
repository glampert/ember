// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: texture_tests.cpp
// Brief: Textures, palettes and sprites through renderer::Renderer on both platforms (D-61), each
//        frame captured and probed: RGBA sprites with nearest filtering, Repeat and Clamp; an
//        indexed sprite and its palette changed between frames; bilinear filtering after the
//        palette lookup; six 512 x 512 textures, more than 32/32's texture VRAM holds, drawn twice
//        each (the PS2's texture cache evicts and uploads mid-frame); a texture destroyed and its
//        slot used again; sprites far past the GS's window, clipped; descriptions refused. Indexed4
//        reads its palette's first 16 colours (the 8 to 15 CSM1 moves included), Rgba5551 its 5-bit
//        channels shifted up 3 and its alpha bit through TEXA; update_texture's pixels draw in the
//        next frame. The PC runs headless and skips without a Vulkan device, as the PcBackend tests
//        do.
// ================================================================================================

#include "ember/engine/assets/decode/gs_swizzle.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/renderer/renderer.hpp"
#include "ember/engine/sys/window.hpp"
#include "ember/engine/test/test.hpp"

#if EMBER_PLATFORM_PC
    #include "ember/engine/pc/gfx/vk/device.hpp"
#endif // EMBER_PLATFORM_PC

using namespace ember;
using namespace ember::renderer;

namespace
{

static Renderer s_renderer;
static sys::Window s_window;

// ---- Test pixels (16-byte aligned, alive for the whole run: textures borrow them) ---------------

// 8 x 8 RGBA: red in columns 0-3, blue in 4-7, alpha 0x80 (1.0).
alignas(16) static u8 s_checker[8 * 8 * 4];

// 128 x 8 indexed: each texel's index is its column.
alignas(16) static u8 s_ramp[128 * 8];

// 128 x 8 indexed: 0 in columns 0-63, 1 in 64-127.
alignas(16) static u8 s_halves[128 * 8];

// 512 x 512 indexed, all 0: six textures share it (each its own palette's colour).
alignas(16) static u8 s_shared[512 * 512];

// 128 x 8 Indexed4, two texels a byte, the first in the low nibble: in rows 0-3 each texel's index
// is its column / 8 (0 to 15); in rows 4-7 indices 2 and 9 alternate, so a byte's two texels differ.
alignas(16) static u8 s_nibbles[128 * 8 / 2];

// 8 x 8 Rgba5551: the top-left quarter R 31, B 16 (248, 0, 128); the bottom-left G 21, B 31
// (0, 168, 248); the right half green with A 0 (transparent).
alignas(16) static u16 s_rgba5551[8 * 8];

// 8 x 8 RGBA, all green: the checker's update.
alignas(16) static u8 s_green[8 * 8 * 4];

void make_pixels()
{
    for (u32 y = 0; y < 8; ++y)
    {
        for (u32 x = 0; x < 8; ++x)
        {
            u8* texel = &s_checker[(y * 8 + x) * 4];
            texel[0] = x < 4 ? 255 : 0;
            texel[1] = 0;
            texel[2] = x < 4 ? 0 : 255;
            texel[3] = 0x80;
        }
        for (u32 x = 0; x < 128; ++x)
        {
            s_ramp[y * 128 + x] = static_cast<u8>(x);
            s_halves[y * 128 + x] = x < 64 ? 0 : 1;
        }
        for (u32 x = 0; x < 128; x += 2)
        {
            s_nibbles[(y * 128 + x) / 2] =
                y < 4 ? static_cast<u8>(x / 8 | (x + 1) / 8 << 4) : static_cast<u8>(2 | 9 << 4);
        }
        for (u32 x = 0; x < 8; ++x)
        {
            const u16 top = static_cast<u16>(31 | 16 << 10 | 0x8000);
            const u16 bottom = static_cast<u16>(21 << 5 | 31 << 10 | 0x8000);
            const u16 clear = static_cast<u16>(31 << 5);
            s_rgba5551[y * 8 + x] = x >= 4 ? clear : (y < 4 ? top : bottom);

            u8* green = &s_green[(y * 8 + x) * 4];
            green[0] = 0;
            green[1] = 255;
            green[2] = 0;
            green[3] = 0x80;
        }
    }
}

std::span<const u8> bytes_of(std::span<const u16> texels)
{
    return { static_cast<const u8*>(static_cast<const void*>(texels.data())), texels.size_bytes() };
}

bool available(const char* test)
{
#if EMBER_PLATFORM_PC
    static int s_gpu = -1;
    if (s_gpu < 0)
    {
        gfx::vk::Device device;
        s_gpu = device.init(gfx::vk::DeviceConfig{}) ? 1 : 0;
        device.shutdown();
    }
    if (s_gpu == 0)
    {
        log::info(log::Channel::Renderer, "%s: skip: no Vulkan device", test);
        return false;
    }
#else
    (void)test;
#endif // EMBER_PLATFORM_PC
    return true;
}

// A renderer for one test: NTSC 32/32 with 16-bit depth (on PS2, 162 pages of texture VRAM).
struct Session
{
    bool ok = false;

    Session()
    {
        make_pixels();
        Config config;
        config.display.standard = VideoStandard::Ntsc;
#if EMBER_PLATFORM_PC
        config.gpu_validation = true;
#endif // EMBER_PLATFORM_PC
        ok = s_renderer.init(config, s_window);
    }

    ~Session() { s_renderer.shutdown(); }
};

struct Rgb
{
    u8 r;
    u8 g;
    u8 b;
};

Rgb pixel(const Image& image, u32 x, u32 y)
{
    const u8* p = image.pixels().data() + (static_cast<usize>(y) * image.width + x) * 3;
    return { p[0], p[1], p[2] };
}

bool near(const Image& image, u32 x, u32 y, Rgb want, u32 tolerance = 3)
{
    const Rgb got = pixel(image, x, y);
    const auto close = [tolerance](u8 a, u8 b)
    {
        return (a > b ? a - b : b - a) <= static_cast<int>(tolerance);
    };
    const bool match = close(got.r, want.r) && close(got.g, want.g) && close(got.b, want.b);
    if (!match)
    {
        log::warning(log::Channel::Renderer, "pixel %u,%u is %u,%u,%u, not %u,%u,%u", x, y, got.r, got.g, got.b, want.r,
                     want.g, want.b);
    }
    return match;
}

template<typename Draw>
void frame(Image& capture, Draw draw)
{
    s_renderer.begin_frame();
    s_renderer.set_clear_color(Color::opaque(0, 0, 0));
    draw(s_renderer.canvas());
    s_renderer.request_capture(capture);
    s_renderer.end_frame();
}

void solid_palette(PaletteColor (&palette)[kPaletteColors], u8 r, u8 g, u8 b)
{
    for (PaletteColor& color : palette)
    {
        color = { r, g, b, 0x80 };
    }
}

} // namespace

EMBER_TEST(Textures, PaletteColorScales)
{
    const PaletteColor opaque = PaletteColor::from_color(Color::opaque(10, 20, 30));
    EMBER_CHECK_EQ(opaque.a, 0x80);
    EMBER_CHECK_EQ(opaque.r, 10);
    EMBER_CHECK(opaque.to_color().a == kColorAlphaOpaque);

    // Above 1.0 (a lit palette's alpha) clamps back to opaque.
    const PaletteColor bright{ 1, 2, 3, 0xF0 };
    EMBER_CHECK(bright.to_color().a == kColorAlphaOpaque);
}

EMBER_TEST(Textures, RefusedDescriptions)
{
    if (!available("Textures.RefusedDescriptions"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    // Not a power of two; indexed narrower than 128; the wrong size of pixels.
    EMBER_CHECK(!s_renderer.create_texture({ TextureFormat::Rgba32, 12, 8, { s_checker, 12 * 8 * 4 } }).is_valid());
    EMBER_CHECK(!s_renderer.create_texture({ TextureFormat::Indexed8, 64, 8, { s_ramp, 64 * 8 } }).is_valid());
    EMBER_CHECK(!s_renderer.create_texture({ TextureFormat::Indexed4, 64, 8, { s_nibbles, 64 * 8 / 2 } }).is_valid());
    EMBER_CHECK(!s_renderer.create_texture({ TextureFormat::Rgba32, 8, 8, { s_checker, 10 } }).is_valid());
    EMBER_CHECK(!s_renderer.create_texture({ TextureFormat::Rgba5551, 8, 8, { s_checker, 8 * 8 * 4 } }).is_valid());
    EMBER_CHECK(!s_renderer.create_texture({ TextureFormat::Indexed4, 128, 8, { s_ramp, sizeof(s_ramp) } }).is_valid());

    // An update of the wrong size, or not 16-byte aligned, leaves the texture as it was.
    const TextureId checker =
        s_renderer.create_texture({ TextureFormat::Rgba32, 8, 8, { s_checker, sizeof(s_checker) } });
    EMBER_REQUIRE(checker.is_valid());
    EMBER_CHECK(!s_renderer.update_texture(checker, { s_green, 16 }));
    EMBER_CHECK(!s_renderer.update_texture(checker, { s_ramp + 4, sizeof(s_green) }));
    EMBER_CHECK(!s_renderer.update_texture({}, { s_green, sizeof(s_green) }));
    s_renderer.destroy_texture(checker);
}

EMBER_TEST(Textures, RgbaSpritesNearestRepeatAndClamp)
{
    if (!available("Textures.RgbaSpritesNearestRepeatAndClamp"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);
    const TextureId checker =
        s_renderer.create_texture({ TextureFormat::Rgba32, 8, 8, { s_checker, sizeof(s_checker) } });
    EMBER_REQUIRE(checker.is_valid());

    Image capture;
    frame(capture,
          [&](Canvas& canvas)
          {
              // Four pixels a texel.
              canvas.sprite({ .texture = checker, .dst = { 0, 0, 32, 8 }, .uv = { 0, 0, 8, 8 } });
              // A texel a pixel over 32 texels: repeating, then clamped.
              canvas.sprite({ .texture = checker,
                              .dst = { 0, 16, 32, 8 },
                              .uv = { 0, 0, 32, 8 },
                              .address_u = TextureAddress::Repeat });
              canvas.sprite({ .texture = checker, .dst = { 0, 32, 32, 8 }, .uv = { 0, 0, 32, 8 } });
              canvas.rect({ 40, 0, 8, 8 }, Color::opaque(0, 255, 0));
          });
    EMBER_REQUIRE(capture.valid());

    const Rgb red{ 255, 0, 0 };
    const Rgb blue{ 0, 0, 255 };
    EMBER_CHECK(near(capture, 2, 4, red));
    EMBER_CHECK(near(capture, 30, 4, blue));
    EMBER_CHECK(near(capture, 9, 20, red)); // texel 9 repeats as 1
    EMBER_CHECK(near(capture, 13, 20, blue));
    EMBER_CHECK(near(capture, 17, 20, red));
    EMBER_CHECK(near(capture, 2, 36, red));
    EMBER_CHECK(near(capture, 17, 36, blue)); // texel 17 clamps to 7
    EMBER_CHECK(near(capture, 44, 4, Rgb{ 0, 255, 0 }));
    EMBER_CHECK(near(capture, 60, 4, Rgb{ 0, 0, 0 }));

    s_renderer.destroy_texture(checker);
}

EMBER_TEST(Textures, IndexedSpriteFollowsItsPalette)
{
    if (!available("Textures.IndexedSpriteFollowsItsPalette"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    PaletteColor colors[kPaletteColors];
    for (u32 i = 0; i < kPaletteColors; ++i)
    {
        colors[i] = { static_cast<u8>(i), static_cast<u8>(255 - i), 7, 0x80 };
    }
    const PaletteId palette = s_renderer.create_palette(colors);
    const TextureId ramp = s_renderer.create_texture({ TextureFormat::Indexed8, 128, 8, { s_ramp, sizeof(s_ramp) } });
    EMBER_REQUIRE(palette.is_valid() && ramp.is_valid());

    const auto draw = [&](Canvas& canvas)
    {
        canvas.sprite({ .texture = ramp, .palette = palette, .dst = { 0, 0, 128, 8 }, .uv = { 0, 0, 128, 8 } });
    };

    Image first;
    frame(first, draw);
    EMBER_REQUIRE(first.valid());
    EMBER_CHECK(near(first, 0, 4, Rgb{ 0, 255, 7 }));
    EMBER_CHECK(near(first, 37, 4, Rgb{ 37, 218, 7 }));
    // Indices whose bits 3 and 4 differ: the ones the GS's CSM1 order moves.
    EMBER_CHECK(near(first, 8, 4, Rgb{ 8, 247, 7 }));
    EMBER_CHECK(near(first, 20, 4, Rgb{ 20, 235, 7 }));
    EMBER_CHECK(near(first, 127, 4, Rgb{ 127, 128, 7 }));

    // The next frame draws with the palette as updated.
    for (u32 i = 0; i < kPaletteColors; ++i)
    {
        colors[i] = { static_cast<u8>(255 - i), static_cast<u8>(i), 99, 0x80 };
    }
    s_renderer.update_palette(palette, colors);

    Image second;
    frame(second, draw);
    EMBER_REQUIRE(second.valid());
    EMBER_CHECK(near(second, 0, 4, Rgb{ 255, 0, 99 }));
    EMBER_CHECK(near(second, 37, 4, Rgb{ 218, 37, 99 }));

    s_renderer.destroy_texture(ramp);
    s_renderer.destroy_palette(palette);
}

EMBER_TEST(Textures, BilinearFiltersAfterTheLookup)
{
    if (!available("Textures.BilinearFiltersAfterTheLookup"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    // Index 0 black, 1 white, every other red: filtering the indices would bring red in, or jump
    // from black to white.
    PaletteColor colors[kPaletteColors];
    solid_palette(colors, 255, 0, 0);
    colors[0] = { 0, 0, 0, 0x80 };
    colors[1] = { 255, 255, 255, 0x80 };
    const PaletteId palette = s_renderer.create_palette(colors);
    const TextureId halves =
        s_renderer.create_texture({ TextureFormat::Indexed8, 128, 8, { s_halves, sizeof(s_halves) } });
    EMBER_REQUIRE(palette.is_valid() && halves.is_valid());

    // Texels 60-67 over 64 pixels: the black-white edge in the middle, eight pixels a texel.
    Image capture;
    frame(capture,
          [&](Canvas& canvas)
          {
              canvas.sprite({ .texture = halves,
                              .palette = palette,
                              .dst = { 0, 0, 64, 8 },
                              .uv = { 60, 0, 8, 1 },
                              .filter = TextureFilter::Bilinear });
          });
    EMBER_REQUIRE(capture.valid());

    EMBER_CHECK(near(capture, 4, 4, Rgb{ 0, 0, 0 }, 16));
    EMBER_CHECK(near(capture, 60, 4, Rgb{ 255, 255, 255 }, 16));

    // Half way between texels 63 and 64: grey, as much red as green.
    const Rgb middle = pixel(capture, 28, 4);
    EMBER_CHECK(middle.r > 90 && middle.r < 165);
    EMBER_CHECK(middle.r >= middle.g ? middle.r - middle.g <= 8 : middle.g - middle.r <= 8);

    s_renderer.destroy_texture(halves);
    s_renderer.destroy_palette(palette);
}

EMBER_TEST(Textures, MoreTexturesThanVram)
{
    if (!available("Textures.MoreTexturesThanVram"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    // Six 512 x 512 PSMT8 textures: 192 pages against 32/32's 162 (less the CLUT slots).
    constexpr u32 kCount = 6;
    TextureId textures[kCount];
    PaletteId palettes[kCount];
    for (u32 i = 0; i < kCount; ++i)
    {
        PaletteColor colors[kPaletteColors];
        solid_palette(colors, static_cast<u8>(40 * i), static_cast<u8>(255 - 40 * i), 100);
        palettes[i] = s_renderer.create_palette(colors);
        textures[i] = s_renderer.create_texture({ TextureFormat::Indexed8, 512, 512, { s_shared, sizeof(s_shared) } });
        EMBER_REQUIRE(textures[i].is_valid() && palettes[i].is_valid());
    }

    // Each drawn twice, in two rounds: every round needs the whole set.
    Image capture;
    frame(capture,
          [&](Canvas& canvas)
          {
              for (u32 round = 0; round < 2; ++round)
              {
                  for (u32 i = 0; i < kCount; ++i)
                  {
                      canvas.sprite({ .texture = textures[i],
                                      .palette = palettes[i],
                                      .dst = { static_cast<f32>(40 * i), static_cast<f32>(40 * round), 32, 32 },
                                      .uv = { 0, 0, 32, 32 } });
                  }
              }
          });
    EMBER_REQUIRE(capture.valid());

    for (u32 round = 0; round < 2; ++round)
    {
        for (u32 i = 0; i < kCount; ++i)
        {
            const Rgb want{ static_cast<u8>(40 * i), static_cast<u8>(255 - 40 * i), 100 };
            EMBER_CHECK(near(capture, 40 * i + 16, 40 * round + 16, want));
        }
    }

    for (u32 i = 0; i < kCount; ++i)
    {
        s_renderer.destroy_texture(textures[i]);
        s_renderer.destroy_palette(palettes[i]);
    }
}

EMBER_TEST(Textures, DestroyedSlotsAreUsedAgain)
{
    if (!available("Textures.DestroyedSlotsAreUsedAgain"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    const TextureId first =
        s_renderer.create_texture({ TextureFormat::Rgba32, 8, 8, { s_checker, sizeof(s_checker) } });
    EMBER_REQUIRE(first.is_valid());
    Image capture;
    frame(capture,
          [&](Canvas& canvas) { canvas.sprite({ .texture = first, .dst = { 0, 0, 8, 8 }, .uv = { 0, 0, 8, 8 } }); });
    s_renderer.destroy_texture(first);
    EMBER_CHECK(!s_renderer.texture_valid(first));

    // The slot comes back with a new generation; the old handle draws a rect of the sprite's colour.
    const TextureId second =
        s_renderer.create_texture({ TextureFormat::Rgba32, 8, 8, { s_checker, sizeof(s_checker) } });
    EMBER_REQUIRE(second.is_valid());
    EMBER_CHECK_EQ(second.index(), first.index());

    frame(
        capture,
        [&](Canvas& canvas)
        {
            canvas.sprite({ .texture = second, .dst = { 0, 0, 8, 8 }, .uv = { 0, 0, 8, 8 } });
            canvas.sprite(
                { .texture = first, .dst = { 16, 0, 8, 8 }, .uv = { 0, 0, 8, 8 }, .color = Color::opaque(0, 255, 0) });
        });
    EMBER_REQUIRE(capture.valid());
    EMBER_CHECK(near(capture, 1, 4, Rgb{ 255, 0, 0 }));
    EMBER_CHECK(near(capture, 6, 4, Rgb{ 0, 0, 255 }));
    EMBER_CHECK(near(capture, 20, 4, Rgb{ 0, 255, 0 }));

    s_renderer.destroy_texture(second);
}

EMBER_TEST(Textures, Indexed4ReadsThePalettesFirst16Colours)
{
    if (!available("Textures.Indexed4ReadsThePalettesFirst16Colours"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    // Entries 0-15 a ramp, every other red: a CLUT read from the wrong place (CSM1 moves 8-15 to
    // the slot's 16-23) brings red in.
    PaletteColor colors[kPaletteColors];
    solid_palette(colors, 255, 0, 0);
    for (u32 i = 0; i < 16; ++i)
    {
        colors[i] = { static_cast<u8>(16 * i), static_cast<u8>(255 - 16 * i), 50, 0x80 };
    }
    const PaletteId palette = s_renderer.create_palette(colors);
    const TextureId bands =
        s_renderer.create_texture({ TextureFormat::Indexed4, 128, 8, { s_nibbles, sizeof(s_nibbles) } });
    EMBER_REQUIRE(palette.is_valid() && bands.is_valid());

    // The bands 1:1; then row 4's first four texels at eight pixels each.
    Image capture;
    frame(capture,
          [&](Canvas& canvas)
          {
              canvas.sprite({ .texture = bands, .palette = palette, .dst = { 0, 0, 128, 8 }, .uv = { 0, 0, 128, 8 } });
              canvas.sprite({ .texture = bands, .palette = palette, .dst = { 0, 16, 32, 8 }, .uv = { 0, 4, 4, 1 } });
          });
    EMBER_REQUIRE(capture.valid());

    for (u32 i = 0; i < 16; ++i)
    {
        EMBER_CHECK(near(capture, 8 * i + 4, 2, Rgb{ static_cast<u8>(16 * i), static_cast<u8>(255 - 16 * i), 50 }));
    }

    // The low nibble is the first texel: 2, 9, 2, 9 (pixel p reads texel 0.5 + p / 8, the GS's
    // mapping, so texel n is under pixels 8n - 4 to 8n + 3).
    const Rgb two{ 32, 223, 50 };
    const Rgb nine{ 144, 111, 50 };
    EMBER_CHECK(near(capture, 1, 20, two));
    EMBER_CHECK(near(capture, 8, 20, nine));
    EMBER_CHECK(near(capture, 16, 20, two));
    EMBER_CHECK(near(capture, 24, 20, nine));

    s_renderer.destroy_texture(bands);
    s_renderer.destroy_palette(palette);
}

EMBER_TEST(Textures, CookedPaletteIsTheGsClut)
{
    if (!available("Textures.CookedPaletteIsTheGsClut"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    // The same 128 colours as PaletteColors and as a cooked CLUT (CSM1 order), each drawn under the
    // ramp (index = column): a CLUT copied in linear order swaps columns 8-15 with 16-23.
    PaletteColor colors[kPaletteColors];
    solid_palette(colors, 0, 0, 0);
    alignas(16) static u32 s_clut[kPaletteColors];
    for (u32 i = 0; i < kPaletteColors; ++i)
    {
        if (i < 128)
        {
            colors[i] = { static_cast<u8>(2 * i), static_cast<u8>(255 - 2 * i), static_cast<u8>((i * 37) & 0xFF),
                          0x80 };
        }
        const PaletteColor& c = colors[i];
        s_clut[assets::decode::gs_csm1_index(i)] = static_cast<u32>(c.r) | static_cast<u32>(c.g) << 8 |
                                                   static_cast<u32>(c.b) << 16 | static_cast<u32>(c.a) << 24;
    }

    const PaletteId plain = s_renderer.create_palette(colors);
    const PaletteId cooked = s_renderer.create_cooked_palette(s_clut);
    const TextureId ramp = s_renderer.create_texture({ TextureFormat::Indexed8, 128, 8, { s_ramp, sizeof(s_ramp) } });
    EMBER_REQUIRE(plain.is_valid() && cooked.is_valid() && ramp.is_valid());

    Image capture;
    frame(capture,
          [&](Canvas& canvas)
          {
              canvas.sprite({ .texture = ramp, .palette = plain, .dst = { 0, 0, 128, 8 }, .uv = { 0, 0, 128, 8 } });
              canvas.sprite({ .texture = ramp, .palette = cooked, .dst = { 0, 16, 128, 8 }, .uv = { 0, 0, 128, 8 } });
          });
    EMBER_REQUIRE(capture.valid());

    for (u32 x = 0; x < 128; ++x)
    {
        const PaletteColor& c = colors[x];
        EMBER_CHECK(near(capture, x, 4, Rgb{ c.r, c.g, c.b }));
        EMBER_CHECK(near(capture, x, 20, Rgb{ c.r, c.g, c.b }));
    }

    s_renderer.destroy_texture(ramp);
    s_renderer.destroy_palette(cooked);
    s_renderer.destroy_palette(plain);
}

EMBER_TEST(Textures, Rgba5551ShiftsItsChannelsAndKeysItsAlpha)
{
    if (!available("Textures.Rgba5551ShiftsItsChannelsAndKeysItsAlpha"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);
    const TextureId texture =
        s_renderer.create_texture({ TextureFormat::Rgba5551, 8, 8, bytes_of(std::span<const u16>{ s_rgba5551 }) });
    EMBER_REQUIRE(texture.is_valid());

    // Four pixels a texel over the clear colour (black): A 0 lets it through.
    Image capture;
    frame(capture, [&](Canvas& canvas)
          { canvas.sprite({ .texture = texture, .dst = { 0, 0, 32, 32 }, .uv = { 0, 0, 8, 8 } }); });
    EMBER_REQUIRE(capture.valid());

    EMBER_CHECK(near(capture, 6, 6, Rgb{ 248, 0, 128 }));
    EMBER_CHECK(near(capture, 6, 26, Rgb{ 0, 168, 248 }));
    EMBER_CHECK(near(capture, 26, 6, Rgb{ 0, 0, 0 }));
    EMBER_CHECK(near(capture, 26, 26, Rgb{ 0, 0, 0 }));

    s_renderer.destroy_texture(texture);
}

EMBER_TEST(Textures, UpdatedPixelsDrawNextFrame)
{
    if (!available("Textures.UpdatedPixelsDrawNextFrame"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);
    const TextureId texture =
        s_renderer.create_texture({ TextureFormat::Rgba32, 8, 8, { s_checker, sizeof(s_checker) } });
    EMBER_REQUIRE(texture.is_valid());

    const auto draw = [&](Canvas& canvas)
    {
        canvas.sprite({ .texture = texture, .dst = { 0, 0, 32, 8 }, .uv = { 0, 0, 8, 8 } });
    };

    // Resident in VRAM after the first frame: the update must evict it, so the next frame uploads
    // the new pixels (PS2), or upload them again (PC).
    Image before;
    frame(before, draw);
    EMBER_REQUIRE(before.valid());
    EMBER_CHECK(near(before, 2, 4, Rgb{ 255, 0, 0 }));

    EMBER_CHECK(s_renderer.update_texture(texture, { s_green, sizeof(s_green) }));
    Image after;
    frame(after, draw);
    EMBER_REQUIRE(after.valid());
    EMBER_CHECK(near(after, 2, 4, Rgb{ 0, 255, 0 }));
    EMBER_CHECK(near(after, 30, 4, Rgb{ 0, 255, 0 }));

    // And back: the checker's pixels were the caller's again on return.
    EMBER_CHECK(s_renderer.update_texture(texture, { s_checker, sizeof(s_checker) }));
    frame(after, draw);
    EMBER_REQUIRE(after.valid());
    EMBER_CHECK(near(after, 30, 4, Rgb{ 0, 0, 255 }));

    s_renderer.destroy_texture(texture);
}

EMBER_TEST(Textures, TextDrawsGlyphs)
{
    if (!available("Textures.TextDrawsGlyphs"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    // 'I' in the debug font over blue: rows 3 to 10 are lit at columns 3 and 4, the shadow one
    // pixel right and down; at scale 2 every texel is two pixels.
    Image capture;
    s_renderer.begin_frame();
    s_renderer.set_clear_color(Color::opaque(0, 0, 255));
    const FontId font = s_renderer.debug_font();
    s_renderer.canvas().text(font, { 0.0f, 0.0f }, Color::opaque(255, 0, 0), 1, "I");
    s_renderer.canvas().text(font, { 32.0f, 0.0f }, Color::opaque(0, 255, 0), 2, "I");
    s_renderer.canvas().text(font, { 64.0f, 0.0f }, Color::opaque(0, 255, 0), 2, "S");
    s_renderer.request_capture(capture);
    s_renderer.end_frame();
    EMBER_REQUIRE(capture.valid());

    EMBER_CHECK(near(capture, 3, 5, Rgb{ 255, 0, 0 }));        // the glyph, in the text's colour
    EMBER_CHECK(near(capture, 5, 5, Rgb{ 0, 0, 0 }));          // its shadow
    EMBER_CHECK(near(capture, 1, 5, Rgb{ 0, 0, 255 }));        // transparent
    EMBER_CHECK(near(capture, 32 + 7, 11, Rgb{ 0, 255, 0 }));  // column 3, row 5 at scale 2
    EMBER_CHECK(near(capture, 32 + 10, 11, Rgb{ 0, 0, 0 }));   // the shadow, a texel right
    EMBER_CHECK(near(capture, 32 + 17, 11, Rgb{ 0, 0, 255 })); // the cell's last column

    // 'S' at scale 2: row 2 lit at columns 1 to 5. The next cell, 'T', has row 2 lit from its
    // column 0: a uv reaching the cell's end would put it in the last pixel column.
    EMBER_CHECK(near(capture, 64 + 3, 4, Rgb{ 0, 255, 0 }));
    EMBER_CHECK(near(capture, 64 + 17, 4, Rgb{ 0, 0, 255 }));
}

EMBER_TEST(Textures, SpritesPastTheWindowAreClipped)
{
    if (!available("Textures.SpritesPastTheWindowAreClipped"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);
    const TextureId checker =
        s_renderer.create_texture({ TextureFormat::Rgba32, 8, 8, { s_checker, sizeof(s_checker) } });
    EMBER_REQUIRE(checker.is_valid());

    // Far past the GS's 4096-pixel window, as a glow projected just in front of the camera is: the
    // PS2 cuts them to the canvas (its registers would not hold them), the picture unchanged.
    Image capture;
    frame(capture,
          [&](Canvas& canvas)
          {
              // Four pixels a texel (the PS2's texel_uv is exact there), repeating, from x -2048: the
              // canvas shows texels 512 to 528, red 0-3 and blue 4-7 of the checker in turn.
              canvas.sprite({ .texture = checker,
                              .dst = { -2048, 0, 2112, 8 },
                              .uv = { 0, 0, 528, 8 },
                              .address_u = TextureAddress::Repeat });
              canvas.rect({ -1.0e8f, 16, 2.0e8f, 8 }, Color::opaque(0, 255, 0));
              canvas.rect({ 1.0e7f, 32, 64, 8 }, Color::opaque(255, 255, 255)); // nothing of it shows
              canvas.rect({ 8, -1.0e7f, 8, 2.0e7f + 40 }, Color::opaque(255, 255, 0));
          });
    EMBER_REQUIRE(capture.valid());

    EMBER_CHECK(near(capture, 6, 4, Rgb{ 255, 0, 0 }));
    EMBER_CHECK(near(capture, 22, 4, Rgb{ 0, 0, 255 }));
    EMBER_CHECK(near(capture, 38, 4, Rgb{ 255, 0, 0 }));
    EMBER_CHECK(near(capture, 54, 4, Rgb{ 0, 0, 255 }));
    EMBER_CHECK(near(capture, 70, 4, Rgb{ 0, 0, 0 })); // past its end
    EMBER_CHECK(near(capture, 2, 20, Rgb{ 0, 255, 0 }));
    EMBER_CHECK(near(capture, 600, 20, Rgb{ 0, 255, 0 }));
    EMBER_CHECK(near(capture, 600, 36, Rgb{ 0, 0, 0 }));
    EMBER_CHECK(near(capture, 12, 36, Rgb{ 255, 255, 0 }));
    EMBER_CHECK(near(capture, 12, 440, Rgb{ 255, 255, 0 }));

    s_renderer.destroy_texture(checker);
}
