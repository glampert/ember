// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: hires-cube: bump-cube's scene over a lit floor, switched live between 480i, 480p, 720p
//        and 1080i (D-72), without a depth buffer in any of them.
//
//   ember-run run build/ps2-debug/bin/hires-cube.elf [-- --mode 720p]
//   ember-run run build/ps2-debug/bin/hires-cube.elf -- --smoketest       # against its references
//   ember-run run build/ps2-debug/bin/hires-cube.elf --bless samples/hires-cube/references/ps2
//   build/pc-debug/bin/hires-cube [--mode 1080i] [--smoketest]
//
// The modes are each 16/16 without depth: 720p is two 1280x720 PSMCT16 buffers and 1080i two
// 1920x512 FRAME-mode fields, 480 of VRAM's 512 pages, which leaves no room for depth; 480i and
// 480p draw the same way, so every mode shows the same picture at its own resolution. Draw order
// is the visibility: the floor, then the cube faces turned to the eye (a convex cube's never
// overlap), then the light's glow.
//
// The cube is bump-cube's: each visible face lights its material's 256 normals into its own
// palette every frame (renderer::light_relief_palette) and draws colour, relief (MultiplyDest) and
// highlight (Add). The materials are cooked at 256 (hires-cube.package.json): the HD modes' 224 KiB
// of texture VRAM holds one face's two maps (128 KiB) at a time, so the texture cache evicts and
// uploads between the faces' draws every frame; the overlay counts it. The floor is a 24 x 24 grid
// lit per vertex, so the orbiting light's pool moves over it.
//
// Pad L1/R1 or keys 1-4 switch modes. An HD mode starts a 15 s countdown back to 480i unless Cross
// (or Enter) keeps it, for a TV that cannot show it. Triangle (or S) pauses the spin, Square (or L)
// the light.
//
//   --mode M      starts in 480i (default), 480p, 720p or 1080i.
//   --smoketest   480i NTSC at frame 60, 720p at 120 and 1080i at 180 (switched at 90 and 150),
//                 each compared with references/<platform>/ (game::Smoketest), input ignored.
// ================================================================================================

#include "ember/engine/assets/asset_id.hpp"
#include "ember/engine/game/game.hpp"
#include "ember/engine/game/smoketest.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/math/matrix.hpp"
#include "ember/engine/math/scalar.hpp"
#include "ember/engine/math/vector.hpp"
#include "ember/engine/renderer/lighting.hpp"
#include "ember/engine/renderer/palette_lighting.hpp"
#include "ember/engine/renderer/render_assets.hpp"
#include "ember/engine/renderer/static_mesh_builder.hpp"
#include "ember/engine/sys/cmdline.hpp"
#include "ember/engine/sys/input/keyboard.hpp"
#include "ember/engine/sys/input/pads.hpp"
#include "ember/engine/sys/input/replay.hpp"

#include <cstring>

using namespace ember;
using namespace ember::renderer;
using sys::input::Key;
using sys::input::PadButton;

namespace
{

constexpr u32 kCells = 8;
constexpr u32 kFloorCells = 24;
constexpr f32 kHalfExtent = 1.0f;
constexpr f32 kFloorHalfExtent = 5.0f;
constexpr f32 kFloorY = -1.7f;
constexpr u32 kMaterials = 3;
constexpr u32 kGlowSize = 128;      // Indexed8 is at least 128 wide (PSMT8 TBW is even)
constexpr f32 kGlowPixels = 120.0f; // the glow sprite's size at a distance of 4, in 448 lines
constexpr f32 kTicksPerSecond = 60.0f;
constexpr u32 kConfirmFrames = 15 * 60;
constexpr Color kBackground = Color::opaque(10, 12, 20);
constexpr Vec3 kEye = { 0.0f, 2.2f, 5.2f };
constexpr Vec3 kTarget = { 0.0f, -0.4f, 0.0f };

constexpr const char* kPackage = "data/packages/hires-cube/hires-cube.epk";
constexpr assets::AssetId kMaterialIds[kMaterials] = { assets::asset_id("bricks.emat"),
                                                       assets::asset_id("paving_stones.emat"),
                                                       assets::asset_id("diamond_plate.emat") };

// Opposite faces share a material, so the three in view show all three.
constexpr u32 kFaceMaterial[kCubeFaces] = { 0, 0, 1, 1, 2, 2 };

enum class Video : u8
{
    I480,
    P480,
    P720,
    I1080,
    Count,
};

constexpr const char* kVideoNames[] = { "480i", "480p", "720p", "1080i" };
static_assert(array_length(kVideoNames) == static_cast<int>(Video::Count));

// The smoketest's frames, and the mode each is in (switched 30 frames before it).
constexpr u32 kSmoketestFrames[] = { 60, 120, 180 };

Video smoketest_video(u32 frame)
{
    return frame < 90 ? Video::I480 : (frame < 150 ? Video::P720 : Video::I1080);
}

constexpr bool is_hd(Video video)
{
    return video == Video::P720 || video == Video::I1080;
}

// Each mode 16/16 without depth (D-72): the HD modes' one layout, and the SD ones drawn the same.
DisplayConfig display_for(Video video, VideoStandard standard)
{
    DisplayConfig display;
    display.standard = standard;
    display.frame_format = FrameFormat::Color16;
    display.depth_format = DepthFormat::None;
    display.pc_resolution = PcResolution::Console;
    switch (video)
    {
    case Video::I480:
        display.output = VideoOutput::Interlaced;
        display.interlace = Interlace::Field;
        break;
    case Video::P480:
        display.output = VideoOutput::Progressive480;
        display.interlace = Interlace::Frame;
        break;
    case Video::P720:
        display.output = VideoOutput::Progressive720;
        display.interlace = Interlace::Frame;
        break;
    case Video::I1080:
        display.output = VideoOutput::Interlaced1080;
        display.interlace = Interlace::Frame;
        break;
    case Video::Count: break;
    }
    return display;
}

Video parse_video(const char* text)
{
    for (u32 i = 0; i < static_cast<u32>(Video::Count); ++i)
    {
        if (text != nullptr && std::strcmp(text, kVideoNames[i]) == 0)
        {
            return static_cast<Video>(i);
        }
    }
    if (text != nullptr)
    {
        log::warning(log::Channel::Game, "hires-cube: --mode takes 480i, 480p, 720p or 1080i, not %s", text);
    }
    return Video::I480;
}

// 128 x 128 indexed: each texel's distance from the centre, 0 to 255 at the edge.
alignas(16) static u8 s_glow[kGlowSize * kGlowSize];

void make_glow()
{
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

    scene.camera.view = look_at(kEye, kTarget, { 0.0f, 1.0f, 0.0f });
    scene.camera.fov_y = 0.9f;
    scene.camera.near_z = 0.5f;
    scene.camera.far_z = 50.0f;

    scene.lights.sky = { 0.20f, 0.23f, 0.30f };
    scene.lights.ground = { 0.07f, 0.06f, 0.05f };
    scene.lights.direction = normalize(Vec3{ 0.5f, -0.4f, -0.8f });
    scene.lights.directional = { 0.14f, 0.16f, 0.22f };

    // Above the floor whatever the orbit: the light's pool moves over it.
    scene.light_position = { 2.4f * math::cos(orbit), 0.5f + 0.8f * math::sin(orbit * 0.7f), 2.4f * math::sin(orbit) };
    scene.light_color = { 1.0f, 0.86f, 0.62f };
    scene.lights.points.push_back({ scene.light_position, 6.5f, scene.light_color });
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

class HiresCube final : public game::Game
{
public:
    game::Config config() const override
    {
        game::Config config;
        config.title = "Ember: hires-cube";
        config.width = 1280;
        config.height = 720;
        config.user_folder = "hires-cube";
        config.assets.enabled = true;

        // The smoketest's pictures must not depend on the console, the options or the frame times.
        const bool smoketest = sys::cmdline::has_flag("--smoketest");
        const Video start = smoketest ? Video::I480 : parse_video(sys::cmdline::flag_value("--mode"));
        config.display = display_for(start, smoketest ? VideoStandard::Ntsc : VideoStandard::Auto);
        config.show_stats = !smoketest;
        return config;
    }

    bool init() override
    {
        if (!m_smoketest.init("hires-cube", kSmoketestFrames))
        {
            return false;
        }

        m_video = m_smoketest.active() ? Video::I480 : parse_video(sys::cmdline::flag_value("--mode"));
        m_standard = m_smoketest.active() ? VideoStandard::Ntsc : VideoStandard::Auto;
        m_shown = m_video;
        if (!m_smoketest.active())
        {
            m_pads.init();
            m_keyboard.init(); // PS2: before the embedded driver is released
        }

        make_glow();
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

        // The floor: the top face of a larger cube, moved down under this one.
        {
            Array<StaticMeshVertex> vertices;
            Array<u16> indices;
            if (!make_cube_face(CubeFace::PosY, kFloorCells, kFloorHalfExtent, mem::Tag::Game, vertices, indices))
            {
                return false;
            }
            m_floor =
                r.create_static_mesh({ { vertices.data(), vertices.size() }, { indices.data(), indices.size() } });
            if (!m_floor.is_valid())
            {
                return false;
            }
        }

        // The materials, loaded before the first frame (the loading the splash covers).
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
            if (m_material[i] == nullptr)
            {
                log::error(log::Channel::Game, "hires-cube: material %u did not load", i);
                return false;
            }
        }

        PaletteColor glow[kPaletteColors];
        make_glow_palette(glow);
        m_glow = r.create_texture({ TextureFormat::Indexed8, kGlowSize, kGlowSize, { s_glow, sizeof(s_glow) } });
        m_glow_palette = r.create_palette(glow);
        return m_glow.is_valid() && m_glow_palette.is_valid();
    }

    // run updates the devices, records or plays them back, before every update (D-53).
    game::InputHook& input_hook() override { return m_replay; }

    void update(const game::FrameInfo& frame) override
    {
        m_frame = frame.index;

        if (m_smoketest.active())
        {
            m_video = smoketest_video(m_frame);
        }
        else
        {
            read_input();
        }

        // An HD mode not kept in time goes back to 480i.
        if (m_confirm_frames > 0 && --m_confirm_frames == 0)
        {
            log::info(log::Channel::Game, "hires-cube: %s not kept: back to 480i",
                      kVideoNames[static_cast<u32>(m_video)]);
            m_video = Video::I480;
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

        // A new mode applies at the next frame's start (Device::restart between frames).
        if (m_video != m_shown)
        {
            if (renderer.set_display(display_for(m_video, m_standard)))
            {
                log::info(log::Channel::Game, "hires-cube: %s", kVideoNames[static_cast<u32>(m_video)]);
                m_shown = m_video;
            }
            else
            {
                m_video = m_shown;
                m_confirm_frames = 0;
            }
        }

        const Scene scene = scene_at(m_spin_ticks, m_light_ticks);
        renderer.set_clear_color(kBackground);
        renderer.set_camera(scene.camera);
        renderer.set_lights(scene.lights);

        // The floor first: with no depth buffer, what is drawn later covers it.
        renderer.draw_static_mesh(m_floor, translation({ 0.0f, kFloorY - kFloorHalfExtent, 0.0f }), floor_material());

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
                continue; // turned away: neither lit nor drawn, so the faces drawn never overlap
            }

            const MaterialAsset& material_asset = *m_material[kFaceMaterial[f]];
            PaletteColor palette[kPaletteColors];
            light_relief_palette(lights, frame, centre, eye, material_asset.normals, m_relief, palette);
            renderer.update_palette(m_face_palette[f], palette);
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
        r.destroy_static_mesh(m_floor);
        assets().release(m_materials); // their textures and palettes go with them
        r.destroy_texture(m_glow);
        r.destroy_palette(m_glow_palette);

        m_pads.shutdown();
        m_keyboard.shutdown();
    }

private:
    void read_input()
    {
        const sys::input::PadState& pad = m_pads.state(sys::input::PadPort::Port0);
        constexpr u32 kVideos = static_cast<u32>(Video::Count);
        u32 video = static_cast<u32>(m_video);

        if (pad.was_pressed(PadButton::R1))
        {
            video = (video + 1) % kVideos;
        }
        if (pad.was_pressed(PadButton::L1))
        {
            video = (video + kVideos - 1) % kVideos;
        }
        constexpr Key kDigits[] = { Key::Digit1, Key::Digit2, Key::Digit3, Key::Digit4 };
        for (u32 i = 0; i < kVideos; ++i)
        {
            if (m_keyboard.was_pressed(kDigits[i]))
            {
                video = i;
            }
        }

        if (video != static_cast<u32>(m_video))
        {
            m_video = static_cast<Video>(video);
            m_confirm_frames = is_hd(m_video) ? kConfirmFrames : 0;
        }

        if (m_confirm_frames > 0 && (pad.was_pressed(PadButton::Cross) || m_keyboard.was_pressed(Key::Enter)))
        {
            m_confirm_frames = 0;
            log::info(log::Channel::Game, "hires-cube: %s kept", kVideoNames[static_cast<u32>(m_video)]);
        }
        if (pad.was_pressed(PadButton::Triangle) || m_keyboard.was_pressed(Key::S))
        {
            m_spin_paused = !m_spin_paused;
        }
        if (pad.was_pressed(PadButton::Square) || m_keyboard.was_pressed(Key::L))
        {
            m_light_paused = !m_light_paused;
        }
    }

    // bump-cube's three passes: colour, the relief through the face's palette, the highlight.
    Material material(u32 face) const
    {
        const MaterialAsset& asset = *m_material[kFaceMaterial[face]];

        Material material;
        material.color = Color::opaque(255, 255, 255);

        MaterialPass colour;
        colour.texture = asset.color;
        colour.palette = asset.color_palette;
        colour.filter = TextureFilter::Bilinear;
        material.passes.push_back(colour);

        MaterialPass relief;
        relief.texture = asset.normal;
        relief.palette = m_face_palette[face];
        relief.blend = PassBlend::MultiplyDest;
        material.passes.push_back(relief);

        MaterialPass highlight;
        highlight.texture = asset.normal;
        highlight.palette = m_face_palette[face];
        highlight.blend = PassBlend::Add;
        highlight.fix = 128;
        material.passes.push_back(highlight);
        return material;
    }

    // Untextured, lit per vertex: the point light's pool shows the grid's shading.
    static Material floor_material()
    {
        Material material;
        material.color = Color::opaque(170, 165, 155);
        material.passes.push_back(MaterialPass{});
        return material;
    }

    // The light's glow: a sprite at its projected position, hidden behind the cube (the canvas is
    // never depth tested) or the eye. Its size follows the canvas's lines.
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
        const f32 size = kGlowPixels * 4.0f / clip.w * height / 448.0f;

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
        // The debug font at 2x in the HD modes, so it reads at their size.
        const u32 scale = renderer.width() > 640 ? 2u : 1u;
        const f32 line = 18.0f * static_cast<f32>(scale);
        const f32 left = 8.0f * static_cast<f32>(scale);
        f32 y = static_cast<f32>(renderer.height()) - line - 6.0f * static_cast<f32>(scale);
        Canvas& canvas = renderer.canvas();
        const FontId font = renderer.debug_font();

        canvas.text(font, { left, y }, Color::opaque(235, 235, 235), scale, "hires-cube  %s  %ux%u  frame %u",
                    kVideoNames[static_cast<u32>(m_shown)], static_cast<u32>(renderer.width()),
                    static_cast<u32>(renderer.height()), m_frame);
        y -= line;

        // Each line fits 80 columns: 640 pixels at 1x, 1280 at 2x.
        const TextureStats stats = renderer.texture_stats();
        if (stats.vram)
        {
            canvas.text(font, { left, y }, Color::opaque(170, 200, 235), scale,
                        "last frame: %u texture uploads (%u KiB), %u evictions", stats.uploads, stats.upload_kib,
                        stats.evictions);
            y -= line;
            canvas.text(font, { left, y }, Color::opaque(170, 200, 235), scale, "VRAM: %u KiB buffers, %u KiB textures",
                        stats.buffers_kib, stats.arena_kib);
            y -= line;
        }

        if (m_smoketest.active())
        {
            return;
        }
        if (m_confirm_frames > 0)
        {
            canvas.text(font, { left, y }, Color::opaque(255, 210, 90), scale,
                        "Keep %s? Cross or Enter. Back to 480i in %u s", kVideoNames[static_cast<u32>(m_video)],
                        (m_confirm_frames + 59) / 60);
            y -= line;
        }
        canvas.text(font, { left, y }, Color::opaque(170, 175, 190), scale,
                    "Triangle or S: spin%s   Square or L: light%s", m_spin_paused ? " (paused)" : "",
                    m_light_paused ? " (paused)" : "");
        y -= line;
        canvas.text(font, { left, y }, Color::opaque(170, 175, 190), scale, "L1/R1 or 1-4: 480i 480p 720p 1080i");
    }

    StaticMeshId m_face[kCubeFaces];
    PaletteId m_face_palette[kCubeFaces];
    StaticMeshId m_floor;
    assets::Asset<MaterialAsset> m_materials[kMaterials];
    const MaterialAsset* m_material[kMaterials] = {};
    TextureId m_glow;
    PaletteId m_glow_palette;
    ReliefLighting m_relief;

    game::Smoketest m_smoketest;
    sys::input::Pads m_pads;
    sys::input::Keyboard m_keyboard;
    sys::input::InputReplay m_replay{ &m_pads, &m_keyboard };

    Video m_video = Video::I480; // asked for
    Video m_shown = Video::I480; // set on the renderer
    VideoStandard m_standard = VideoStandard::Auto;
    u32 m_confirm_frames = 0; // an HD mode's countdown back to 480i, 0 when kept (or SD)
    u32 m_frame = 0;
    u32 m_spin_ticks = 0;
    u32 m_light_ticks = 0;
    bool m_spin_paused = false;
    bool m_light_paused = false;
};

EMBER_IMPL_GAME_MAIN(HiresCube)
