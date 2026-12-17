// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: lit-cube: a spinning cube, lit per vertex and textured in two passes (R3, D-63).
//
//   ember-run run build/ps2-debug/bin/lit-cube.elf -- --verify
//   build/pc-debug/bin/lit-cube --verify
//
//   --verify   captures frame 30 and probes the centre of every face turned to the camera against
//              renderer/lighting.hpp's reference: the lit colour times the checker (Modulate), plus
//              the glow (Add, FIX 0.5) when it is on. Logs "lit-cube: PASS|FAIL" and exits 1 on a
//              failure, writing the capture to user/captures/lit-cube.png.
//   --no-glow  draws the checker pass alone (one pass): the lighting without the animated rings.
//   --stats    the frame rate and times, as every game.
//
// The scene: an 8 x 8 grid cube (make_cube_grid), turning with the frame number, lit by a sky and ground
// ambient, a directional light and two coloured point lights orbiting it. Its material has two
// passes: an RGBA checker Modulated by the light, and an indexed ring texture added over it whose
// palette cycles every frame (the glow; --no-glow leaves it out).
//
// The probes are where each value is exact by construction: a face's centre is a grid vertex (its
// own lit colour, no interpolation), the checker's squares are offset so u, v = 0.5 lies inside one,
// and the rings are 6 texels wide, so the glow's centre is palette entry 0 whatever the filter.
// ================================================================================================

#include "ember/engine/game/game.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/math/matrix.hpp"
#include "ember/engine/math/scalar.hpp"
#include "ember/engine/math/vector.hpp"
#include "ember/engine/renderer/image.hpp"
#include "ember/engine/renderer/lighting.hpp"
#include "ember/engine/renderer/static_mesh_builder.hpp"
#include "ember/engine/sys/cmdline.hpp"

using namespace ember;
using namespace ember::renderer;

namespace
{

constexpr u32 kVerifyFrame = 30;
constexpr u32 kCells = 8;
constexpr f32 kHalfExtent = 1.0f;
constexpr u32 kCheckerSize = 64;
constexpr u32 kGlowSize = 128;
constexpr u8 kGlowFix = 64; // 0.5
constexpr Color kBackground = Color::opaque(16, 18, 28);
constexpr Color kMaterial = Color::opaque(255, 255, 255);

// 64 x 64 RGBA: 8-texel squares of two colours, offset by 4 so the centre (32) is inside one.
alignas(16) static u8 s_checker[kCheckerSize * kCheckerSize * 4];

// 128 x 128 indexed: rings 6 texels wide around the centre, each ring's index its number.
alignas(16) static u8 s_glow[kGlowSize * kGlowSize];

constexpr PaletteColor kCheckerA = { 220, 200, 150, 0x80 };
constexpr PaletteColor kCheckerB = { 90, 110, 160, 0x80 };

void make_pixels()
{
    for (u32 y = 0; y < kCheckerSize; ++y)
    {
        for (u32 x = 0; x < kCheckerSize; ++x)
        {
            const PaletteColor c = (((x + 4) / 8) + ((y + 4) / 8)) % 2 == 0 ? kCheckerA : kCheckerB;
            u8* texel = &s_checker[(y * kCheckerSize + x) * 4];
            texel[0] = c.r;
            texel[1] = c.g;
            texel[2] = c.b;
            texel[3] = c.a;
        }
    }

    for (u32 y = 0; y < kGlowSize; ++y)
    {
        for (u32 x = 0; x < kGlowSize; ++x)
        {
            // Texel centres from the texture's centre (64, 64), in whole rings of 6.
            const f32 dx = static_cast<f32>(x) + 0.5f - 64.0f;
            const f32 dy = static_cast<f32>(y) + 0.5f - 64.0f;
            const u32 ring = static_cast<u32>(math::sqrt(dx * dx + dy * dy) / 6.0f);
            s_glow[y * kGlowSize + x] = static_cast<u8>(ring < 255 ? ring : 255);
        }
    }
}

// The glow's palette at a frame: a warm pulse running outwards over the rings.
PaletteColor glow_color(u32 index, u32 frame)
{
    const u32 phase = (frame * 3 + 256 - (index * 24) % 256) % 256;
    const u32 up = phase < 128 ? phase : 255 - phase; // 0 to 127
    return { static_cast<u8>(up), static_cast<u8>(up / 2), static_cast<u8>(up / 4), 0x80 };
}

struct Scene
{
    Mat4 transform;
    Camera camera;
    Lights lights;
};

// Everything that moves follows the frame number, so frame 30 is the same on every run.
Scene scene_at(u32 frame)
{
    const f32 t = static_cast<f32>(frame) * (1.0f / 60.0f);

    Scene scene;
    scene.transform = rotation_x(t * 0.45f) * rotation_y(t * 0.7f);

    scene.camera.view = look_at({ 0.0f, 1.3f, 4.2f }, { 0.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f });
    scene.camera.fov_y = 0.9f;
    scene.camera.near_z = 0.5f;
    scene.camera.far_z = 50.0f;

    scene.lights.sky = { 0.32f, 0.36f, 0.45f };
    scene.lights.ground = { 0.10f, 0.08f, 0.06f };
    scene.lights.direction = normalize(Vec3{ -0.4f, -1.0f, -0.6f });
    scene.lights.directional = { 0.75f, 0.70f, 0.60f };

    const f32 orbit = t * 1.3f;
    scene.lights.points.push_back(
        { { 2.2f * math::cos(orbit), 0.6f, 2.2f * math::sin(orbit) }, 3.5f, { 0.9f, 0.35f, 0.2f } });
    scene.lights.points.push_back(
        { { -2.2f * math::cos(orbit), -0.4f, -2.2f * math::sin(orbit) }, 3.5f, { 0.2f, 0.4f, 1.0f } });
    return scene;
}

u8 add_clamped(u32 a, u32 b)
{
    return static_cast<u8>(a + b > 255 ? 255 : a + b);
}

} // namespace

class LitCube final : public game::Game
{
public:
    game::Config config() const override
    {
        game::Config config;
        config.title = "Ember: lit-cube";
        config.width = 640;
        config.height = 448;
        config.user_folder = "lit-cube";
        return config;
    }

    bool init() override
    {
        m_verify = sys::cmdline::has_flag("--verify");
        m_glow_on = !sys::cmdline::has_flag("--no-glow");
        make_pixels();

        Array<StaticMeshVertex> vertices;
        Array<u16> indices;
        if (!make_cube_grid(kCells, kHalfExtent, mem::Tag::Game, vertices, indices))
        {
            return false;
        }

        Renderer& r = renderer();

        m_cube = r.create_static_mesh({ { vertices.data(), vertices.size() }, { indices.data(), indices.size() } });

        m_checker =
            r.create_texture({ TextureFormat::Rgba32, kCheckerSize, kCheckerSize, { s_checker, sizeof(s_checker) } });
        m_glow = r.create_texture({ TextureFormat::Indexed8, kGlowSize, kGlowSize, { s_glow, sizeof(s_glow) } });

        m_glow_palette = r.create_palette();

        return m_cube.is_valid() && m_checker.is_valid() && m_glow.is_valid() && m_glow_palette.is_valid();
    }

    void update(const game::FrameInfo& frame) override { m_frame = frame.index; }

    void render(Renderer& renderer) override
    {
        if (m_checking)
        {
            check(renderer);
        }

        PaletteColor glow[kPaletteColors];
        for (u32 i = 0; i < kPaletteColors; ++i)
        {
            glow[i] = glow_color(i, m_frame);
        }
        renderer.update_palette(m_glow_palette, glow);

        const Scene scene = scene_at(m_frame);
        renderer.set_clear_color(kBackground);
        renderer.set_camera(scene.camera);
        renderer.set_lights(scene.lights);
        renderer.draw_static_mesh(m_cube, scene.transform, material());

        renderer.canvas().text(renderer.debug_font(), { 8.0f, static_cast<f32>(renderer.height()) - 24.0f },
                               Color::opaque(235, 235, 235), 1, "Ember: lit-cube  frame %u", m_frame);

        if (m_verify && m_frame == kVerifyFrame)
        {
            renderer.request_capture(m_capture);
            m_checking = true;
        }
    }

    void shutdown() override
    {
        Renderer& r = renderer();
        r.destroy_static_mesh(m_cube);
        r.destroy_texture(m_checker);
        r.destroy_texture(m_glow);
        r.destroy_palette(m_glow_palette);
        m_capture.reset();
    }

private:
    Material material() const
    {
        Material material;
        material.color = kMaterial;

        MaterialPass checker;
        checker.texture = m_checker;
        checker.filter = TextureFilter::Bilinear;
        material.passes.push_back(checker);
        if (!m_glow_on)
        {
            return material;
        }

        MaterialPass glow;
        glow.texture = m_glow;
        glow.palette = m_glow_palette;
        glow.function = TextureFunction::Decal;
        glow.blend = PassBlend::Add;
        glow.fix = kGlowFix;
        material.passes.push_back(glow);
        return material;
    }

    // The probes of the captured frame (kVerifyFrame, drawn with its palette).
    void check(Renderer& renderer)
    {
        m_checking = false;
        if (!m_capture.valid())
        {
            log::error(log::Channel::Game, "lit-cube: FAIL (no capture)");
            request_quit(1);
            return;
        }

        const Scene scene = scene_at(kVerifyFrame);
        const f32 aspect = renderer.display_aspect();
        const Mat4 view_projection =
            scene.camera.view * perspective(scene.camera.fov_y, aspect, scene.camera.near_z, scene.camera.far_z);
        const ModelLights lights = to_model_space(scene.lights, scene.transform);
        const Vec3 eye = transform_point({ 0.0f, 0.0f, 0.0f }, inverse_affine(scene.camera.view));
        const PaletteColor glow = glow_color(0, kVerifyFrame);

        constexpr Vec3 kNormals[6] = { { 1.0f, 0.0f, 0.0f },  { -1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f },
                                       { 0.0f, -1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f },  { 0.0f, 0.0f, -1.0f } };
        constexpr u32 kTolerance = 8;

        u32 probed = 0;
        u32 bad = 0;
        for (const Vec3& normal : kNormals)
        {
            // The face's centre in the world: turned towards the eye, and well inside the picture.
            const Vec3 centre = normal * kHalfExtent;
            const Vec3 world = transform_point(centre, scene.transform);
            const Vec3 world_normal = normalize(transform_direction(normal, scene.transform));
            if (dot(world_normal, normalize(eye - world)) < 0.2f)
            {
                continue;
            }

            const Vec4 clip = project(centre, scene.transform * view_projection);
            const f32 x = (clip.x / clip.w * 0.5f + 0.5f) * static_cast<f32>(m_capture.width);
            const f32 y = (clip.y / clip.w * 0.5f + 0.5f) * static_cast<f32>(m_capture.height);
            const u32 px = static_cast<u32>(x);
            const u32 py = static_cast<u32>(y);

            // The lit colour times the checker's square at the centre (Modulate: Ct * Cv / 128),
            // then the glow's entry 0 times FIX.
            const GsColor lit = shade(light_vertex(lights, centre, normal), Color::opaque(255, 255, 255), kMaterial);
            const PaletteColor texel = kCheckerA;
            const auto modulate = [](u32 t, u32 v)
            {
                const u32 value = t * v / 128;
                return value > 255 ? 255u : value;
            };
            const u32 glow_scale = m_glow_on ? kGlowFix : 0u;
            const u8 want[3] = { add_clamped(modulate(texel.r, lit.r), glow.r * glow_scale / 128),
                                 add_clamped(modulate(texel.g, lit.g), glow.g * glow_scale / 128),
                                 add_clamped(modulate(texel.b, lit.b), glow.b * glow_scale / 128) };

            const u8* const pixel = m_capture.rgb.get() + (static_cast<usize>(py) * m_capture.width + px) * 3;
            u32 error = 0;
            for (u32 c = 0; c < 3; ++c)
            {
                const u32 e = pixel[c] > want[c] ? pixel[c] - want[c] : want[c] - pixel[c];
                error = e > error ? e : error;
            }
            ++probed;
            if (error > kTolerance)
            {
                ++bad;
                log::error(log::Channel::Game, "lit-cube: face (%d,%d,%d) at %u,%u is %u,%u,%u, not %u,%u,%u",
                           static_cast<int>(normal.x), static_cast<int>(normal.y), static_cast<int>(normal.z), px, py,
                           pixel[0], pixel[1], pixel[2], want[0], want[1], want[2]);
            }
        }

        // The background stays the clear colour.
        const u8* const corner = m_capture.rgb.get() + (static_cast<usize>(8) * m_capture.width + 8) * 3;
        const bool background = corner[0] == kBackground.r && corner[1] == kBackground.g && corner[2] == kBackground.b;

        if (probed >= 2 && bad == 0 && background)
        {
            log::info(log::Channel::Game, "lit-cube: PASS (%u faces probed)", probed);
            request_quit();
        }
        else
        {
            log::error(log::Channel::Game, "lit-cube: FAIL (%u of %u faces off by more than %u%s)", bad, probed,
                       kTolerance, background ? "" : "; the background is not the clear colour");
            write_capture(m_capture, "lit-cube");
            request_quit(1);
        }
    }

    StaticMeshId m_cube;
    TextureId m_checker;
    TextureId m_glow;
    PaletteId m_glow_palette;

    Image m_capture;
    u32 m_frame = 0;
    bool m_verify = false;
    bool m_glow_on = true;
    bool m_checking = false;
};

EMBER_IMPL_GAME_MAIN(LitCube)
