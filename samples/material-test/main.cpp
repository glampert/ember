// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: material-test: bump-cube's three materials as ember-cook cooks them (R4, D-64, D-71:
//        `.emat` files in material-test.epk), on both platforms.
//
//   ember-run run build/ps2-debug/bin/material-test.elf -- --verify
//   build/pc-debug/bin/material-test --verify
//
//   --verify   captures frame 10 and compares every pixel of every sprite with the cooked data
//              (palette[indices[texel]], the indices decoded from each map's GS memory image and
//              the palette from its CLUT; 32-bit colour within 3). Logs "material-test: PASS|FAIL"
//              and exits 1 on a failure, writing the capture to user/captures/material-test.png.
//
// Three columns, one a material: its colour map on top, its normal map below, each a 192 x 192
// crop of the 512 x 512 at 1:1, nearest. The normal map draws through a palette of its normals
// as RGB (n * 0.5 + 0.5, NormalGL's encoding). Six 512 x 512 indexed textures are 192 pages,
// more than 32/32's texture VRAM, so the PS2's texture cache evicts and uploads within the frame.
// ================================================================================================

#include "ember/engine/assets/asset_id.hpp"
#include "ember/engine/assets/decode/gs_swizzle.hpp"
#include "ember/engine/game/game.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/renderer/image.hpp"
#include "ember/engine/renderer/render_assets.hpp"
#include "ember/engine/sys/cmdline.hpp"

using namespace ember;
using namespace ember::renderer;

namespace
{

constexpr u32 kVerifyFrame = 10;
constexpr u32 kMaterials = 3;
constexpr f32 kCrop = 192.0f;
constexpr f32 kCropOrigin = 64.0f; // the crop's top-left texel
constexpr Color kBackground = Color::opaque(24, 24, 32);

constexpr const char* kPackage = "data/packages/material-test/material-test.epk";
constexpr assets::AssetId kMaterialIds[kMaterials] = { assets::asset_id("bricks.emat"),
                                                       assets::asset_id("paving_stones.emat"),
                                                       assets::asset_id("diamond_plate.emat") };

// Where a material's maps draw.
Rect colour_rect(u32 material)
{
    return { 16.0f + 208.0f * static_cast<f32>(material), 16.0f, kCrop, kCrop };
}

Rect normal_rect(u32 material)
{
    return { 16.0f + 208.0f * static_cast<f32>(material), 232.0f, kCrop, kCrop };
}

// A normal's colour in NormalGL's encoding, opaque in the GS scale.
PaletteColor normal_colour(const Vec3& n)
{
    const auto channel = [](f32 c)
    {
        const f32 value = (c + 1.0f) * 127.5f + 0.5f;
        return static_cast<u8>(value < 0.0f ? 0.0f : (value > 255.0f ? 255.0f : value));
    };
    return { channel(n.x), channel(n.y), channel(n.z), 0x80 };
}

} // namespace

class MaterialTest final : public game::Game
{
public:
    game::Config config() const override
    {
        game::Config config;
        config.title = "Ember: material-test";
        config.width = 640;
        config.height = 448;
        config.user_folder = "material-test";
        config.assets.enabled = true;
        return config;
    }

    bool init() override
    {
        m_verify = sys::cmdline::has_flag("--verify");

        Renderer& r = renderer();
        if (!assets().mount(kPackage))
        {
            return false;
        }
        for (u32 i = 0; i < kMaterials; ++i)
        {
            m_materials[i] = assets().request<MaterialAsset>(kMaterialIds[i]);
        }
        assets().wait_all();

        for (u32 i = 0; i < kMaterials; ++i)
        {
            m_material[i] = assets().get(m_materials[i]);
            if (m_material[i] == nullptr || m_material[i]->normals.size() != kPaletteColors)
            {
                log::error(log::Channel::Game, "material-test: material %u did not load with %u normals", i,
                           kPaletteColors);
                return false;
            }

            for (u32 n = 0; n < kPaletteColors; ++n)
            {
                m_normal_colours[i][n] = normal_colour(m_material[i]->normals[n]);
            }
            m_normal_palette[i] = r.create_palette(m_normal_colours[i]);
            if (!m_normal_palette[i].is_valid())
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

        renderer.set_clear_color(kBackground);
        Canvas& canvas = renderer.canvas();
        const Rect crop = { kCropOrigin, kCropOrigin, kCrop, kCrop };
        for (u32 i = 0; i < kMaterials; ++i)
        {
            const MaterialAsset& material = *m_material[i];
            canvas.sprite(
                { .texture = material.color, .palette = material.color_palette, .dst = colour_rect(i), .uv = crop });
            canvas.sprite(
                { .texture = material.normal, .palette = m_normal_palette[i], .dst = normal_rect(i), .uv = crop });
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
        for (u32 i = 0; i < kMaterials; ++i)
        {
            r.destroy_palette(m_normal_palette[i]);
        }
        assets().release(m_materials); // their textures and palettes go with them
        m_capture.reset();
    }

private:
    // Every pixel of a sprite against palette[indices[texel]] (1:1, nearest: pixel k is texel
    // origin + k). Returns the pixels off by more than the tolerance.
    u32 check_sprite(const Rect& dst, std::span<const u8> indices, const PaletteColor* palette, u32 width, u32& first_x,
                     u32& first_y) const
    {
        constexpr u32 kTolerance = 3;
        const u32 x0 = static_cast<u32>(dst.x);
        const u32 y0 = static_cast<u32>(dst.y);
        const u32 origin = static_cast<u32>(kCropOrigin);
        u32 bad = 0;
        for (u32 y = 0; y < static_cast<u32>(kCrop); ++y)
        {
            for (u32 x = 0; x < static_cast<u32>(kCrop); ++x)
            {
                const PaletteColor want = palette[indices[(origin + y) * width + origin + x]];
                const u8* const pixel =
                    m_capture.rgb.get() + (static_cast<usize>(y0 + y) * m_capture.width + x0 + x) * 3;
                const auto off = [](u8 a, u8 b)
                {
                    return (a > b ? a - b : b - a) > static_cast<int>(kTolerance);
                };
                if (off(pixel[0], want.r) || off(pixel[1], want.g) || off(pixel[2], want.b))
                {
                    if (bad == 0)
                    {
                        first_x = x0 + x;
                        first_y = y0 + y;
                    }
                    ++bad;
                }
            }
        }
        return bad;
    }

    void check()
    {
        m_checking = false;
        if (!m_capture.valid())
        {
            log::error(log::Channel::Game, "material-test: FAIL (no capture)");
            request_quit(1);
            return;
        }

        // Each map's indices from its cooked memory image, the colour map's palette from its CLUT.
        const MaterialAsset& first = *m_material[0];
        const usize texels = static_cast<usize>(first.width) * first.height;
        const mem::UniquePtr<u8[]> indices = mem::make_unique<u8[]>(mem::Tag::Game, texels);
        const std::span<u8> decoded{ indices.get(), texels };

        u32 bad = 0;
        u32 first_x = 0;
        u32 first_y = 0;
        for (u32 i = 0; i < kMaterials; ++i)
        {
            const MaterialAsset& material = *m_material[i];
            PaletteColor colours[kPaletteColors];
            for (u32 c = 0; c < kPaletteColors; ++c)
            {
                const u32 word = material.file.color.clut[assets::decode::gs_csm1_index(c)];
                colours[c] = { static_cast<u8>(word), static_cast<u8>(word >> 8), static_cast<u8>(word >> 16),
                               static_cast<u8>(word >> 24) };
            }

            if (material.width != first.width || material.height != first.height ||
                !assets::decode_texture_level(material.file.color, 0, decoded, mem::Tag::Game))
            {
                ++bad;
                continue;
            }
            bad += check_sprite(colour_rect(i), decoded, colours, material.width, first_x, first_y);

            if (!assets::decode_texture_level(material.file.normal, 0, decoded, mem::Tag::Game))
            {
                ++bad;
                continue;
            }
            bad += check_sprite(normal_rect(i), decoded, m_normal_colours[i], material.width, first_x, first_y);
        }

        if (bad == 0)
        {
            log::info(log::Channel::Game, "material-test: PASS (%u sprites, %ux%u)", 2 * kMaterials, m_capture.width,
                      m_capture.height);
            request_quit();
        }
        else
        {
            log::error(log::Channel::Game, "material-test: FAIL (%u pixels off, the first at %u,%u)", bad, first_x,
                       first_y);
            write_capture(m_capture, "material-test");
            request_quit(1);
        }
    }

    assets::Asset<MaterialAsset> m_materials[kMaterials];
    const MaterialAsset* m_material[kMaterials] = {};
    PaletteId m_normal_palette[kMaterials];
    PaletteColor m_normal_colours[kMaterials][kPaletteColors];

    Image m_capture;
    u32 m_frame = 0;
    bool m_verify = false;
    bool m_checking = false;
};

EMBER_IMPL_GAME_MAIN(MaterialTest)
