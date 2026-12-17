// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: bump-cube: a spinning cube lit per texel through palettes it lights every frame (R5, the
//        M3 gate scene; rendering.md §2.6, D-65).
//
//   ember-run run build/ps2-debug/bin/bump-cube.elf
//   ember-run run build/ps2-debug/bin/bump-cube.elf -- --smoketest      # against its references
//   ember-run run build/ps2-debug/bin/bump-cube.elf --bless samples/bump-cube/references/ps2
//   build/pc-debug/bin/bump-cube [--smoketest]
//
// The scene: six faces of 8 x 8 cells, each its own mesh so each can have its own palette, three
// materials (ember-tex's bakes of ambientCG's Bricks113A, PavingStones138 and DiamondPlate008C) on
// opposite pairs, so the three faces in view always show all three. A warm point light orbits the
// cube over a cool directional fill and a sky/ground hemisphere; a glow sprite marks it.
//
// Each frame, every face turned to the eye lights its material's 256 normals into its own palette
// (renderer::light_relief_palette: alpha the relief, RGB the highlight) and draws three passes:
//   1. the colour map, Modulated by the per-vertex light (VU1 StaticLit / static_mesh.vert);
//   2. the normal map through the face's palette, MultiplyDest: the colour times the relief;
//   3. the normal map again, Add: the highlight, Modulated by the vertex light (its window).
//
// Modes (pad L1/R1, or keys 1-3): Bump (all three passes), Flat (pass 1 only: per-vertex
// lighting), Light only (pass 1 on grey, then 2 and 3: the relief without the colour). Cross (or
// S) pauses the spin, Square (or L) the light. --stats is on: the frame rate and times.
//
//   --smoketest   pins NTSC FIELD 32/32 + Z16 (640 x 448), ignores input and hides the frame times,
//                 then captures frame 60 (Bump), 120 (Flat) and 180 (Light only) and compares each
//                 with references/<platform>/ (game::Smoketest). Logs
//                 "bump-cube: smoketest PASS|FAIL" and exits 1 on a failure, writing the capture
//                 and a diff picture to user/captures/. With --bless it writes new references.
// ================================================================================================

#include "ember/engine/game/game.hpp"
#include "ember/engine/game/smoketest.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/math/matrix.hpp"
#include "ember/engine/math/scalar.hpp"
#include "ember/engine/math/vector.hpp"
#include "ember/engine/renderer/lighting.hpp"
#include "ember/engine/renderer/material_image.hpp"
#include "ember/engine/renderer/palette_lighting.hpp"
#include "ember/engine/renderer/static_mesh_builder.hpp"
#include "ember/engine/sys/cmdline.hpp"
#include "ember/engine/sys/input/keyboard.hpp"
#include "ember/engine/sys/input/pads.hpp"
#include "ember/engine/sys/input/replay.hpp"

#include "material/bricks.material.hpp"
#include "material/diamond_plate.material.hpp"
#include "material/paving_stones.material.hpp"

using namespace ember;
using namespace ember::renderer;
using sys::input::Key;
using sys::input::PadButton;

namespace
{

constexpr u32 kCells = 8;
constexpr f32 kHalfExtent = 1.0f;
constexpr u32 kMaterials = 3;
constexpr u32 kGreySize = 8;
constexpr u32 kGlowSize = 128;      // Indexed8 is at least 128 wide (PSMT8 TBW is even)
constexpr f32 kGlowPixels = 120.0f; // the glow sprite's size at a distance of 4
constexpr f32 kTicksPerSecond = 60.0f;
constexpr Color kBackground = Color::opaque(10, 12, 20);
constexpr Vec3 kEye = { 0.0f, 1.0f, 4.0f };

// The smoketest's frames and the mode each shows.
constexpr u32 kSmoketestFrames[] = { 60, 120, 180 };

const MaterialImage* const kImages[kMaterials] = { &material::kBricks, &material::kPavingStones,
                                                   &material::kDiamondPlate };

// Opposite faces share a material, so the three in view show all three.
constexpr u32 kFaceMaterial[kCubeFaces] = { 0, 0, 1, 1, 2, 2 };

enum class Mode : u8
{
    Bump,
    Flat,
    LightOnly,
    Count,
};

constexpr const char* kModeNames[] = { "Bump", "Flat", "Light only" };
static_assert(sizeof(kModeNames) / sizeof(kModeNames[0]) == static_cast<u32>(Mode::Count));

Mode smoketest_mode(u32 frame)
{
    return frame < 90 ? Mode::Bump : (frame < 150 ? Mode::Flat : Mode::LightOnly);
}

// 8 x 8 mid grey, opaque (GS scale alpha): Light only's colour map.
alignas(16) static u8 s_grey[kGreySize * kGreySize * 4];

// 128 x 128 indexed: each texel's distance from the centre, 0 to 255 at the edge.
alignas(16) static u8 s_glow[kGlowSize * kGlowSize];

void make_pixels()
{
    for (u32 i = 0; i < kGreySize * kGreySize; ++i)
    {
        s_grey[i * 4 + 0] = 150;
        s_grey[i * 4 + 1] = 150;
        s_grey[i * 4 + 2] = 150;
        s_grey[i * 4 + 3] = 0x80;
    }

    constexpr f32 kCentre = static_cast<f32>(kGlowSize) * 0.5f;
    for (u32 y = 0; y < kGlowSize; ++y)
    {
        for (u32 x = 0; x < kGlowSize; ++x)
        {
            const f32 dx = static_cast<f32>(x) + 0.5f - kCentre;
            const f32 dy = static_cast<f32>(y) + 0.5f - kCentre;
            const f32 r = math::min(math::sqrt(dx * dx + dy * dy) / kCentre, 1.0f);
            s_glow[y * kGlowSize + x] = static_cast<u8>(r * 255.0f);
        }
    }
}

// The glow's palette: white, its alpha falling off with the square of the distance.
void make_glow_palette(PaletteColor (&out)[kPaletteColors])
{
    for (u32 i = 0; i < kPaletteColors; ++i)
    {
        const f32 fade = 1.0f - static_cast<f32>(i) / 255.0f;
        out[i] = { 255, 255, 255, static_cast<u8>(fade * fade * 128.0f) };
    }
}

struct Scene
{
    Mat4 transform;
    Camera camera;
    Lights lights;
    Vec3 light_position;
    Vec3 light_color;
};

// Everything follows the two clocks (ticks of 1/60 s), so a frame number gives one picture.
Scene scene_at(u32 spin_ticks, u32 light_ticks)
{
    const f32 spin = static_cast<f32>(spin_ticks) / kTicksPerSecond;
    const f32 orbit = static_cast<f32>(light_ticks) / kTicksPerSecond * 0.9f;

    Scene scene;
    scene.transform = rotation_x(spin * 0.31f) * rotation_y(spin * 0.53f);

    scene.camera.view = look_at(kEye, { 0.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f });
    scene.camera.fov_y = 0.9f;
    scene.camera.near_z = 0.5f;
    scene.camera.far_z = 50.0f;

    scene.lights.sky = { 0.20f, 0.23f, 0.30f };
    scene.lights.ground = { 0.07f, 0.06f, 0.05f };
    scene.lights.direction = normalize(Vec3{ 0.5f, -0.4f, -0.8f });
    scene.lights.directional = { 0.18f, 0.20f, 0.26f };

    scene.light_position = { 2.3f * math::cos(orbit), 1.1f * math::sin(orbit * 0.7f), 2.3f * math::sin(orbit) };
    scene.light_color = { 1.0f, 0.86f, 0.62f };
    scene.lights.points.push_back({ scene.light_position, 6.0f, scene.light_color });
    return scene;
}

// Whether the segment from `from` to `to` crosses the cube (model space), by the slab test.
bool segment_hits_cube(const Vec3& from, const Vec3& to)
{
    const f32 origin[3] = { from.x, from.y, from.z };
    const f32 delta[3] = { to.x - from.x, to.y - from.y, to.z - from.z };
    f32 enter = 0.0f;
    f32 leave = 1.0f;
    for (u32 axis = 0; axis < 3; ++axis)
    {
        if (math::abs(delta[axis]) < 1e-6f)
        {
            if (origin[axis] < -kHalfExtent || origin[axis] > kHalfExtent)
            {
                return false;
            }
            continue;
        }
        f32 t0 = (-kHalfExtent - origin[axis]) / delta[axis];
        f32 t1 = (kHalfExtent - origin[axis]) / delta[axis];
        if (t0 > t1)
        {
            const f32 swap = t0;
            t0 = t1;
            t1 = swap;
        }
        enter = math::max(enter, t0);
        leave = math::min(leave, t1);
        if (enter > leave)
        {
            return false;
        }
    }
    return true;
}

u8 to_channel(f32 value)
{
    return static_cast<u8>(math::clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
}

} // namespace

class BumpCube final : public game::Game
{
public:
    game::Config config() const override
    {
        game::Config config;
        config.title = "Ember: bump-cube";
        config.width = 640;
        config.height = 448;
        config.user_folder = "bump-cube";

        // The smoketest's pictures must not depend on the console, the options or the frame times.
        const bool smoketest = sys::cmdline::has_flag("--smoketest");
        config.show_stats = !smoketest;
        if (smoketest)
        {
            config.display.output = VideoOutput::Interlaced;
            config.display.standard = VideoStandard::Ntsc;
            config.display.interlace = Interlace::Field;
            config.display.frame_format = FrameFormat::Color32;
            config.display.depth_format = DepthFormat::Depth16;
            config.display.pc_resolution = PcResolution::Console;
        }
        return config;
    }

    bool init() override
    {
        if (!m_smoketest.init("bump-cube", kSmoketestFrames))
        {
            return false;
        }

        if (!m_smoketest.active())
        {
            m_pads.init();
            m_keyboard.init(); // PS2: before the embedded driver is released
        }

        make_pixels();
        Renderer& r = renderer();

        for (u32 f = 0; f < kCubeFaces; ++f)
        {
            Array<StaticMeshVertex> vertices;
            Array<u16> indices;
            if (!make_cube_face(static_cast<CubeFace>(f), kCells, kHalfExtent, mem::Tag::Game, vertices, indices))
            {
                return false;
            }
            m_face[f] =
                r.create_static_mesh({ { vertices.data(), vertices.size() }, { indices.data(), indices.size() } });
            m_face_palette[f] = r.create_palette();
            if (!m_face[f].is_valid() || !m_face_palette[f].is_valid())
            {
                return false;
            }
        }

        for (u32 i = 0; i < kMaterials; ++i)
        {
            const MaterialImage& image = *kImages[i];
            if (image.normal_count > kPaletteColors)
            {
                log::error(log::Channel::Game, "bump-cube: %s has %u normals", image.name,
                           static_cast<u32>(image.normal_count));
                return false;
            }
            m_colour[i] = r.create_texture({ image.color_format, image.width, image.height, image.color_indices });
            m_normal[i] = r.create_texture({ image.normal_format, image.width, image.height, image.normal_indices });
            m_colour_palette[i] =
                r.create_palette(std::span<const PaletteColor, kPaletteColors>{ image.color_palette, kPaletteColors });
            if (!m_colour[i].is_valid() || !m_normal[i].is_valid() || !m_colour_palette[i].is_valid())
            {
                return false;
            }
        }

        PaletteColor glow[kPaletteColors];
        make_glow_palette(glow);
        m_grey = r.create_texture({ TextureFormat::Rgba32, kGreySize, kGreySize, { s_grey, sizeof(s_grey) } });
        m_glow = r.create_texture({ TextureFormat::Indexed8, kGlowSize, kGlowSize, { s_glow, sizeof(s_glow) } });
        m_glow_palette = r.create_palette(glow);
        return m_grey.is_valid() && m_glow.is_valid() && m_glow_palette.is_valid();
    }

    // run updates the devices, records or plays them back, before every update (D-53).
    game::InputHook& input_hook() override { return m_replay; }

    void update(const game::FrameInfo& frame) override
    {
        m_frame = frame.index;

        if (m_smoketest.active())
        {
            m_mode = smoketest_mode(m_frame);
        }
        else
        {
            read_input();
        }

        m_spin_ticks += m_spin_paused ? 0u : 1u;
        m_light_ticks += m_light_paused ? 0u : 1u;
    }

    void render(Renderer& renderer) override
    {
        switch (m_smoketest.frame(renderer, m_frame))
        {
        case game::SmoketestStatus::Passed: request_quit(0); break;
        case game::SmoketestStatus::Failed: request_quit(1); break;
        default: break;
        }

        const Scene scene = scene_at(m_spin_ticks, m_light_ticks);
        renderer.set_clear_color(kBackground);
        renderer.set_camera(scene.camera);
        renderer.set_lights(scene.lights);

        const ModelLights lights = to_model_space(scene.lights, scene.transform);
        const Mat4 to_model = inverse_affine(scene.transform);
        const Vec3 eye = transform_point(kEye, to_model);

        for (u32 f = 0; f < kCubeFaces; ++f)
        {
            const CubeFace face = static_cast<CubeFace>(f);
            const TangentFrame frame = cube_face_frame(face);
            const Vec3 centre = frame.normal * kHalfExtent;
            if (dot(frame.normal, eye - centre) <= 0.0f)
            {
                continue; // turned away: neither lit nor drawn
            }

            const MaterialImage& image = *kImages[kFaceMaterial[f]];
            if (m_mode != Mode::Flat)
            {
                PaletteColor palette[kPaletteColors];
                light_relief_palette(lights, frame, centre, eye, { image.normals, image.normal_count }, m_relief,
                                     palette);
                renderer.update_palette(m_face_palette[f], palette);
            }
            renderer.draw_static_mesh(m_face[f], scene.transform, material(f));
        }

        draw_glow(renderer, scene, to_model, eye);
        draw_overlay(renderer);
    }

    void shutdown() override
    {
        Renderer& r = renderer();
        for (u32 f = 0; f < kCubeFaces; ++f)
        {
            r.destroy_static_mesh(m_face[f]);
            r.destroy_palette(m_face_palette[f]);
        }
        for (u32 i = 0; i < kMaterials; ++i)
        {
            r.destroy_texture(m_colour[i]);
            r.destroy_texture(m_normal[i]);
            r.destroy_palette(m_colour_palette[i]);
        }
        r.destroy_texture(m_grey);
        r.destroy_texture(m_glow);
        r.destroy_palette(m_glow_palette);

        m_pads.shutdown();
        m_keyboard.shutdown();
    }

private:
    void read_input()
    {
        const sys::input::PadState& pad = m_pads.state(sys::input::PadPort::Port0);
        constexpr u32 kModes = static_cast<u32>(Mode::Count);
        u32 mode = static_cast<u32>(m_mode);

        if (pad.was_pressed(PadButton::R1))
        {
            mode = (mode + 1) % kModes;
        }
        if (pad.was_pressed(PadButton::L1))
        {
            mode = (mode + kModes - 1) % kModes;
        }
        if (m_keyboard.was_pressed(Key::Digit1))
        {
            mode = 0;
        }
        if (m_keyboard.was_pressed(Key::Digit2))
        {
            mode = 1;
        }
        if (m_keyboard.was_pressed(Key::Digit3))
        {
            mode = 2;
        }
        m_mode = static_cast<Mode>(mode);

        if (pad.was_pressed(PadButton::Cross) || m_keyboard.was_pressed(Key::S))
        {
            m_spin_paused = !m_spin_paused;
        }
        if (pad.was_pressed(PadButton::Square) || m_keyboard.was_pressed(Key::L))
        {
            m_light_paused = !m_light_paused;
        }
    }

    Material material(u32 face) const
    {
        const u32 index = kFaceMaterial[face];

        Material material;
        material.color = Color::opaque(255, 255, 255);

        MaterialPass colour;
        colour.texture = m_mode == Mode::LightOnly ? m_grey : m_colour[index];
        colour.palette = m_mode == Mode::LightOnly ? PaletteId{} : m_colour_palette[index];
        colour.filter = TextureFilter::Bilinear;
        material.passes.push_back(colour);
        if (m_mode == Mode::Flat)
        {
            return material;
        }

        MaterialPass relief;
        relief.texture = m_normal[index];
        relief.palette = m_face_palette[face];
        relief.blend = PassBlend::MultiplyDest;
        material.passes.push_back(relief);

        MaterialPass highlight;
        highlight.texture = m_normal[index];
        highlight.palette = m_face_palette[face];
        highlight.blend = PassBlend::Add;
        highlight.fix = 128;
        material.passes.push_back(highlight);
        return material;
    }

    // The light's glow: a sprite at its projected position, hidden behind the cube (the canvas is
    // never depth tested) or the eye.
    void draw_glow(Renderer& renderer, const Scene& scene, const Mat4& to_model, const Vec3& eye)
    {
        if (segment_hits_cube(eye, transform_point(scene.light_position, to_model)))
        {
            return;
        }

        const Mat4 view_projection = scene.camera.view * perspective(scene.camera.fov_y, renderer.display_aspect(),
                                                                     scene.camera.near_z, scene.camera.far_z);
        const Vec4 clip = project(scene.light_position, view_projection);
        if (clip.w <= scene.camera.near_z)
        {
            return;
        }

        const f32 width = static_cast<f32>(renderer.width());
        const f32 height = static_cast<f32>(renderer.height());
        const f32 x = (clip.x / clip.w * 0.5f + 0.5f) * width;
        const f32 y = (clip.y / clip.w * 0.5f + 0.5f) * height;
        const f32 size = kGlowPixels * 4.0f / clip.w;

        Sprite sprite;
        sprite.texture = m_glow;
        sprite.palette = m_glow_palette;
        sprite.dst = { x - size * 0.5f, y - size * 0.5f, size, size };
        sprite.uv = { 0.0f, 0.0f, static_cast<f32>(kGlowSize), static_cast<f32>(kGlowSize) };
        sprite.color = Color::opaque(to_channel(scene.light_color.x), to_channel(scene.light_color.y),
                                     to_channel(scene.light_color.z));
        sprite.filter = TextureFilter::Bilinear;
        renderer.canvas().sprite(sprite);
    }

    void draw_overlay(Renderer& renderer)
    {
        const f32 bottom = static_cast<f32>(renderer.height()) - 24.0f;
        renderer.canvas().text(renderer.debug_font(), { 8.0f, bottom }, Color::opaque(235, 235, 235), 1,
                               "bump-cube  %s  frame %u", kModeNames[static_cast<u32>(m_mode)], m_frame);
        if (!m_smoketest.active())
        {
            renderer.canvas().text(renderer.debug_font(), { 8.0f, bottom - 18.0f }, Color::opaque(170, 175, 190), 1,
                                   "L1/R1 or 1-3: mode   X or S: spin%s   [] or L: light%s",
                                   m_spin_paused ? " (paused)" : "", m_light_paused ? " (paused)" : "");
        }
    }

    StaticMeshId m_face[kCubeFaces];
    PaletteId m_face_palette[kCubeFaces];
    TextureId m_colour[kMaterials];
    TextureId m_normal[kMaterials];
    PaletteId m_colour_palette[kMaterials];
    TextureId m_grey;
    TextureId m_glow;
    PaletteId m_glow_palette;
    ReliefLighting m_relief;

    game::Smoketest m_smoketest;
    sys::input::Pads m_pads;
    sys::input::Keyboard m_keyboard;
    sys::input::InputReplay m_replay{ &m_pads, &m_keyboard };

    Mode m_mode = Mode::Bump;
    u32 m_frame = 0;
    u32 m_spin_ticks = 0;
    u32 m_light_ticks = 0;
    bool m_spin_paused = false;
    bool m_light_paused = false;
};

EMBER_IMPL_GAME_MAIN(BumpCube)
