// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: cooked_texture_tests.cpp
// Brief: Cooked textures (renderer::TextureAsset, D-69) loaded from the unit tests' textures.epk
//        and drawn through renderer::Renderer on both platforms, each frame captured and compared
//        pixel for pixel with the level the GS must sample, decoded from the cooked memory image:
//        a mipmapped Indexed8 texture at levels 0 to 3 (K from its sprites' texels a pixel), placed
//        after another texture so its levels relocate; Indexed4, Rgba5551 and Rgba32 at their own
//        levels; the fallback kept resident with its texture; a cooked material's colour map drawn
//        against its indices and CLUT, and a cooked displacement made into a surface. The PC runs
//        headless and skips without a Vulkan device, as the Textures tests do.
// ================================================================================================

#include "ember/engine/assets/asset_id.hpp"
#include "ember/engine/assets/decode/gs_swizzle.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/renderer/render_assets.hpp"
#include "ember/engine/renderer/renderer.hpp"
#include "ember/engine/sys/window.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

#if EMBER_PLATFORM_PC
    #include "ember/engine/pc/gfx/vk/device.hpp"
#endif // EMBER_PLATFORM_PC

using namespace ember;
using namespace ember::renderer;

namespace
{

constexpr const char* kTexturePackage = "data/packages/ember-unit-tests/textures.epk";
constexpr const char* kSurfacePackage = "data/packages/ember-unit-tests/surfaces.epk";

constexpr assets::AssetId kProbe = assets::asset_id("probe.png");
constexpr assets::AssetId kProbeFallback = assets::asset_id("probe.png#fallback");
constexpr assets::AssetId kNibbles = assets::asset_id("nibbles.png");
constexpr assets::AssetId kCells = assets::asset_id("cells.png");
constexpr assets::AssetId kGlass = assets::asset_id("glass.png");

static Renderer s_renderer;
static sys::Window s_window;

// 8 x 8 RGBA, all white: a texture drawn before the cooked ones, so they are placed past it.
alignas(16) static u8 s_white[8 * 8 * 4];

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

// A renderer (NTSC 32/32) and a manager with the renderer's loaders and textures.epk mounted.
struct Session
{
    sys::fs::AsyncReader reader;
    assets::AssetManager manager;
    bool ok = false;

    Session()
    {
        std::memset(s_white, 0xFF, sizeof(s_white));
        Config config;
        config.display.standard = VideoStandard::Ntsc;
#if EMBER_PLATFORM_PC
        config.gpu_validation = true;
#endif // EMBER_PLATFORM_PC
        ok = s_renderer.init(config, s_window) && reader.init(16, 4) && manager.init({}, reader) &&
             manager.mount(kTexturePackage) && manager.mount(kSurfacePackage);
        if (ok)
        {
            register_asset_loaders(manager, s_renderer);
            manager.set_mode(assets::Mode::BlockingAtFence);
        }
    }

    // Assets before the renderer: their textures go through it.
    ~Session()
    {
        manager.shutdown();
        reader.shutdown();
        s_renderer.shutdown();
    }

    const TextureAsset* load(assets::AssetId id, assets::Asset<TextureAsset>& out)
    {
        out = manager.request<TextureAsset>(id);
        manager.wait_all();
        return manager.get(out);
    }
};

struct Rgb
{
    u8 r;
    u8 g;
    u8 b;
};

// One level of a cooked texture as the GS holds it: the rects written into a memory image as
// PSMCT32 at DBW 1, the level read back at its TBP and TBW (assets/decode/gs_swizzle.hpp), each
// texel as the colour it draws over black (a palette's colour, Rgba5551's channels << 3, alpha 0
// as black).
struct DecodedLevel
{
    u32 width = 0;
    u32 height = 0;
    mem::UniquePtr<Rgb[]> colors;

    Rgb at(u32 x, u32 y) const { return colors[static_cast<usize>(y) * width + x]; }
};

bool decode_level(const TextureAsset& texture, u32 level, DecodedLevel& out)
{
    using namespace assets::decode;
    const assets::TextureFile& file = texture.file;

    const usize memory_bytes = static_cast<usize>(file.header->blocks) * kGsBlockBytes;
    const mem::UniquePtr<u8[]> memory = mem::make_unique<u8[]>(mem::Tag::Textures, memory_bytes);
    for (const assets::TextureRect& rect : file.rects)
    {
        const u8* words = file.upload.data() + static_cast<usize>(rect.qword_offset) * 16u;
        for (u32 y = 0; y < rect.height; ++y)
        {
            for (u32 x = 0; x < rect.width; ++x, words += 4)
            {
                u32 word;
                std::memcpy(&word, words, 4);
                if (!write_gs_pixel({ memory.get(), memory_bytes }, GsPsm::Ct32, rect.block, 1, rect.x + x, rect.y + y,
                                    word))
                {
                    return false;
                }
            }
        }
    }

    const assets::TextureLevel& info = file.levels[level];
    const GsPsm psm = texture.format == TextureFormat::Indexed8   ? GsPsm::T8
                      : texture.format == TextureFormat::Indexed4 ? GsPsm::T4
                      : texture.format == TextureFormat::Rgba5551 ? GsPsm::Ct16
                                                                  : GsPsm::Ct32;
    out.width = info.width;
    out.height = info.height;
    out.colors = mem::make_unique<Rgb[]>(mem::Tag::Textures, static_cast<usize>(info.width) * info.height);

    for (u32 y = 0; y < info.height; ++y)
    {
        for (u32 x = 0; x < info.width; ++x)
        {
            u32 unit = 0;
            if (!read_gs_pixel({ memory.get(), memory_bytes }, psm, info.block, info.buffer_width, x, y, unit))
            {
                return false;
            }

            Rgb color{ 0, 0, 0 };
            switch (texture.format)
            {
            case TextureFormat::Indexed8:
            case TextureFormat::Indexed4:
            {
                const u32 word = file.clut[gs_csm1_index(unit)]; // the CLUT is in CSM1 order
                color = { static_cast<u8>(word), static_cast<u8>(word >> 8), static_cast<u8>(word >> 16) };
                break;
            }
            case TextureFormat::Rgba5551:
                if ((unit & 0x8000u) != 0)
                {
                    color = { static_cast<u8>((unit & 0x1Fu) << 3), static_cast<u8>(((unit >> 5) & 0x1Fu) << 3),
                              static_cast<u8>(((unit >> 10) & 0x1Fu) << 3) };
                }
                break;
            case TextureFormat::Rgba32:
                if ((unit >> 24) != 0)
                {
                    color = { static_cast<u8>(unit), static_cast<u8>(unit >> 8), static_cast<u8>(unit >> 16) };
                }
                break;
            }
            out.colors[static_cast<usize>(y) * info.width + x] = color;
        }
    }
    return true;
}

Rgb pixel(const Image& image, u32 x, u32 y)
{
    const u8* p = image.pixels().data() + (static_cast<usize>(y) * image.width + x) * 3;
    return { p[0], p[1], p[2] };
}

// The pixels of a w x h sprite at (x0, y0) that differ (by more than 3 a channel) from the level
// drawn 1:1; the first is logged.
u32 mismatches(const Image& capture, u32 x0, u32 y0, const DecodedLevel& level, const char* what)
{
    u32 wrong = 0;
    for (u32 y = 0; y < level.height; ++y)
    {
        for (u32 x = 0; x < level.width; ++x)
        {
            const Rgb got = pixel(capture, x0 + x, y0 + y);
            const Rgb want = level.at(x, y);
            const auto close = [](u8 a, u8 b)
            {
                return (a > b ? a - b : b - a) <= 3;
            };
            if (!close(got.r, want.r) || !close(got.g, want.g) || !close(got.b, want.b))
            {
                if (wrong == 0)
                {
                    log::warning(log::Channel::Renderer, "%s: texel %u,%u drew %u,%u,%u, not %u,%u,%u", what, x, y,
                                 got.r, got.g, got.b, want.r, want.g, want.b);
                }
                ++wrong;
            }
        }
    }
    return wrong;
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

} // namespace

EMBER_TEST(Textures, CookedLevelsDrawAtTheirLod)
{
    if (!available("Textures.CookedLevelsDrawAtTheirLod"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    assets::Asset<TextureAsset> asset;
    const TextureAsset* probe = session.load(kProbe, asset);
    EMBER_REQUIRE(probe != nullptr && probe->texture.is_valid() && probe->palette.is_valid());
    EMBER_CHECK_EQ(probe->levels, 4u);

    const TextureId white = s_renderer.create_texture({ TextureFormat::Rgba32, 8, 8, { s_white, sizeof(s_white) } });
    EMBER_REQUIRE(white.is_valid());

    // The whole texture into 64, 32, 16 and 8 pixels: 1, 2, 4 and 8 texels a pixel, LOD 0 to 3.
    // The white sprite comes first, so the probe is placed past its block and its levels move.
    constexpr u32 kX[4] = { 0, 80, 128, 160 };
    Image capture;
    frame(capture,
          [&](Canvas& canvas)
          {
              canvas.sprite({ .texture = white, .dst = { 300, 300, 8, 8 }, .uv = { 0, 0, 8, 8 } });
              for (u32 l = 0; l < 4; ++l)
              {
                  const f32 side = static_cast<f32>(64u >> l);
                  canvas.sprite({ .texture = probe->texture,
                                  .palette = probe->palette,
                                  .dst = { static_cast<f32>(kX[l]), 0, side, side },
                                  .uv = { 0, 0, 64, 64 },
                                  .mip_filter = MipFilter::Nearest });
              }
          });
    EMBER_REQUIRE(capture.valid());

    DecodedLevel levels[4];
    for (u32 l = 0; l < 4; ++l)
    {
        EMBER_REQUIRE(decode_level(*probe, l, levels[l]));
        EMBER_CHECK_EQ(mismatches(capture, kX[l], 0, levels[l], "probe"), 0u);
    }

    // The levels differ, so a wrong one would show: level 1 is not level 0's every other texel.
    u32 same = 0;
    for (u32 y = 0; y < 32; ++y)
    {
        for (u32 x = 0; x < 32; ++x)
        {
            const Rgb a = levels[1].at(x, y);
            const Rgb b = levels[0].at(x * 2, y * 2);
            same += a.r == b.r && a.g == b.g && a.b == b.b ? 1u : 0u;
        }
    }
    EMBER_CHECK(same < 32u * 32u / 2u);

    s_renderer.destroy_texture(white);
    session.manager.release(asset);
}

EMBER_TEST(Textures, CookedFormatsDrawTheirTexels)
{
    if (!available("Textures.CookedFormatsDrawTheirTexels"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    assets::Asset<TextureAsset> assets[3];
    const TextureAsset* nibbles = session.load(kNibbles, assets[0]);
    const TextureAsset* cells = session.load(kCells, assets[1]);
    const TextureAsset* glass = session.load(kGlass, assets[2]);
    EMBER_REQUIRE(nibbles != nullptr && cells != nullptr && glass != nullptr);
    EMBER_CHECK(nibbles->format == TextureFormat::Indexed4 && nibbles->palette.is_valid());
    EMBER_CHECK(cells->format == TextureFormat::Rgba5551 && !cells->palette.is_valid());
    EMBER_CHECK(glass->format == TextureFormat::Rgba32 && glass->levels == 1);

    // Each 1:1 (level 0), and Indexed4 and Rgba5551 at half size too (level 1).
    Image capture;
    frame(capture,
          [&](Canvas& canvas)
          {
              const auto draw = [&](const TextureAsset& t, f32 x, f32 scale)
              {
                  canvas.sprite(
                      { .texture = t.texture,
                        .palette = t.palette,
                        .dst = { x, 0, static_cast<f32>(t.width) * scale, static_cast<f32>(t.height) * scale },
                        .uv = { 0, 0, static_cast<f32>(t.width), static_cast<f32>(t.height) },
                        .mip_filter = MipFilter::Nearest });
              };
              draw(*nibbles, 0, 1.0f);
              draw(*nibbles, 40, 0.5f);
              draw(*cells, 64, 1.0f);
              draw(*cells, 88, 0.5f);
              draw(*glass, 104, 1.0f);
          });
    EMBER_REQUIRE(capture.valid());

    DecodedLevel level;
    EMBER_REQUIRE(decode_level(*nibbles, 0, level));
    EMBER_CHECK_EQ(mismatches(capture, 0, 0, level, "nibbles"), 0u);
    EMBER_REQUIRE(decode_level(*nibbles, 1, level));
    EMBER_CHECK_EQ(mismatches(capture, 40, 0, level, "nibbles level 1"), 0u);
    EMBER_REQUIRE(decode_level(*cells, 0, level));
    EMBER_CHECK_EQ(mismatches(capture, 64, 0, level, "cells"), 0u);
    EMBER_REQUIRE(decode_level(*cells, 1, level));
    EMBER_CHECK_EQ(mismatches(capture, 88, 0, level, "cells level 1"), 0u);
    EMBER_REQUIRE(decode_level(*glass, 0, level));
    EMBER_CHECK_EQ(mismatches(capture, 104, 0, level, "glass"), 0u);

    // A cooked texture's pixels are its file's: no update.
    EMBER_CHECK(!s_renderer.update_texture(glass->texture, { s_white, 32 * 16 * 4 }));

    session.manager.release(assets);
}

EMBER_TEST(Textures, CookedFallbackStaysWithItsTexture)
{
    if (!available("Textures.CookedFallbackStaysWithItsTexture"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    assets::Asset<TextureAsset> asset;
    const TextureAsset* probe = session.load(kProbe, asset);
    EMBER_REQUIRE(probe != nullptr);
    EMBER_REQUIRE(probe->fallback.valid());

    const TextureAsset* fallback = session.manager.get(probe->fallback);
    EMBER_REQUIRE(fallback != nullptr);
    EMBER_CHECK(session.manager.state(kProbeFallback) == assets::State::Resident);
    EMBER_CHECK_EQ(fallback->width, 32u);
    EMBER_CHECK_EQ(fallback->levels, 3u);
    EMBER_CHECK(!fallback->fallback.valid());
    EMBER_CHECK(fallback->texture.is_valid() && fallback->palette.is_valid());

    // The fallback's first level is the texture's 32 x 32 one.
    DecodedLevel small;
    DecodedLevel second;
    EMBER_REQUIRE(decode_level(*fallback, 0, small) && decode_level(*probe, 1, second));
    EMBER_REQUIRE(small.width == 32 && second.width == 32 && small.height == 32 && second.height == 32);
    EMBER_CHECK(std::memcmp(small.colors.get(), second.colors.get(), 32 * 32 * sizeof(Rgb)) == 0);

    // It goes with its texture.
    session.manager.release(asset);
    EMBER_CHECK(session.manager.state(kProbe) == assets::State::Unloaded);
    EMBER_CHECK(session.manager.state(kProbeFallback) == assets::State::Unloaded);
}

EMBER_TEST(Textures, CookedMaterialsAndDisplacementsLoad)
{
    if (!available("Textures.CookedMaterialsAndDisplacementsLoad"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    assets::Asset<MaterialAsset> material_asset =
        session.manager.request<MaterialAsset>(assets::asset_id("bricks.emat"));
    assets::Asset<DisplacementAsset> displacement_asset =
        session.manager.request<DisplacementAsset>(assets::asset_id("bricks.edis"));
    session.manager.wait_all();
    const MaterialAsset* material = session.manager.get(material_asset);
    const DisplacementAsset* displacement = session.manager.get(displacement_asset);
    EMBER_REQUIRE(material != nullptr && displacement != nullptr);

    EMBER_CHECK(material->color.is_valid() && material->color_palette.is_valid() && material->normal.is_valid());
    EMBER_CHECK_EQ(material->normals.size(), 256u);
    EMBER_CHECK(displacement->relief.is_valid());
    EMBER_CHECK_EQ(displacement->image.size, 128u);
    EMBER_CHECK_EQ(displacement->image.levels[3].size(), displacement_level_points(8));
    EMBER_CHECK(displacement->image.relief_normals != nullptr && displacement->image.relief_normal_count > 0);

    // The colour map 1:1 through its palette: every texel its CLUT's colour.
    Image capture;
    frame(capture,
          [&](Canvas& canvas)
          {
              canvas.sprite({ .texture = material->color,
                              .palette = material->color_palette,
                              .dst = { 0, 0, 128, 128 },
                              .uv = { 0, 0, 128, 128 } });
          });
    EMBER_REQUIRE(capture.valid());

    TextureAsset colour;
    colour.format = TextureFormat::Indexed8;
    colour.file = material->file.color;
    DecodedLevel level;
    EMBER_REQUIRE(decode_level(colour, 0, level));
    EMBER_CHECK_EQ(mismatches(capture, 0, 0, level, "bricks"), 0u);

    // The displacement makes a surface (its points used where the cooked file holds them).
    const TangentFrame face{ { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };
    const DisplacedSurfaceId surface = s_renderer.create_displaced_surface({ &displacement->image, face, {}, 1.0f });
    EMBER_CHECK(surface.is_valid());
    s_renderer.destroy_displaced_surface(surface);

    session.manager.release(material_asset);
    session.manager.release(displacement_asset);
}
