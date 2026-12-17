// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: material-test: bump-cube's three materials as `ember-tex material` bakes them (R4, D-64),
//        on both platforms.
//
//   ember-run run build/ps2-debug/bin/material-test.elf -- --verify
//   build/pc-debug/bin/material-test --verify
//
//   --verify   captures frame 10 and compares every pixel of every sprite with the baked data
//              (palette[indices[texel]], 32-bit colour within 3). Logs "material-test: PASS|FAIL"
//              and exits 1 on a failure, writing the capture to user/captures/material-test.png.
//
// Three columns, one a material: its colour map on top, its normal map below, each a 192 x 192
// crop of the 512 x 512 at 1:1, nearest. The normal map draws through a palette of its normals
// as RGB (n * 0.5 + 0.5, NormalGL's encoding). Six 512 x 512 indexed textures are 192 pages,
// more than 32/32's texture VRAM, so the PS2's texture cache evicts and uploads within the frame.
// ================================================================================================

#include "ember/engine/game/game.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/renderer/image.hpp"
#include "ember/engine/renderer/material_image.hpp"
#include "ember/engine/sys/cmdline.hpp"

#include "material/bricks.material.hpp"
#include "material/diamond_plate.material.hpp"
#include "material/paving_stones.material.hpp"

using namespace ember;
using namespace ember::renderer;

namespace
{

constexpr u32 kVerifyFrame = 10;
constexpr u32 kMaterials = 3;
constexpr f32 kCrop = 192.0f;
constexpr f32 kCropOrigin = 64.0f; // the crop's top-left texel
constexpr Color kBackground = Color::opaque(24, 24, 32);

const MaterialImage* const kImages[kMaterials] = { &material::kBricks, &material::kPavingStones,
                                                   &material::kDiamondPlate };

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
        return config;
    }

    bool init() override
    {
        m_verify = sys::cmdline::has_flag("--verify");

        Renderer& r = renderer();
        for (u32 i = 0; i < kMaterials; ++i)
        {
            const MaterialImage& image = *kImages[i];
            if (image.normal_count != kPaletteColors)
            {
                log::error(log::Channel::Game, "material-test: %s has %u normals, not %u", image.name,
                           static_cast<u32>(image.normal_count), kPaletteColors);
                return false;
            }

            for (u32 n = 0; n < kPaletteColors; ++n)
            {
                m_normal_colours[i][n] = normal_colour(image.normals[n]);
            }

            m_colour[i] = r.create_texture({ image.color_format, image.width, image.height, image.color_indices });
            m_normal[i] = r.create_texture({ image.normal_format, image.width, image.height, image.normal_indices });
            m_colour_palette[i] =
                r.create_palette(std::span<const PaletteColor, kPaletteColors>{ image.color_palette, kPaletteColors });
            m_normal_palette[i] = r.create_palette(m_normal_colours[i]);
            if (!m_colour[i].is_valid() || !m_normal[i].is_valid() || !m_colour_palette[i].is_valid() ||
                !m_normal_palette[i].is_valid())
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
            canvas.sprite(
                { .texture = m_colour[i], .palette = m_colour_palette[i], .dst = colour_rect(i), .uv = crop });
            canvas.sprite(
                { .texture = m_normal[i], .palette = m_normal_palette[i], .dst = normal_rect(i), .uv = crop });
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
            r.destroy_texture(m_colour[i]);
            r.destroy_texture(m_normal[i]);
            r.destroy_palette(m_colour_palette[i]);
            r.destroy_palette(m_normal_palette[i]);
        }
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

        u32 bad = 0;
        u32 first_x = 0;
        u32 first_y = 0;
        for (u32 i = 0; i < kMaterials; ++i)
        {
            const MaterialImage& image = *kImages[i];
            bad +=
                check_sprite(colour_rect(i), image.color_indices, image.color_palette, image.width, first_x, first_y);
            bad +=
                check_sprite(normal_rect(i), image.normal_indices, m_normal_colours[i], image.width, first_x, first_y);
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

    TextureId m_colour[kMaterials];
    TextureId m_normal[kMaterials];
    PaletteId m_colour_palette[kMaterials];
    PaletteId m_normal_palette[kMaterials];
    PaletteColor m_normal_colours[kMaterials][kPaletteColors];

    Image m_capture;
    u32 m_frame = 0;
    bool m_verify = false;
    bool m_checking = false;
};

EMBER_IMPL_GAME_MAIN(MaterialTest)
