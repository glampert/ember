// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: displace-cube: a spinning cube whose faces' height maps are moved out along their normals
//        (R6, D-66; rendering.md §2.6), the relief the points leave out lit through palettes every
//        frame as bump-cube lights its normal maps. Modelled on maxsdk's examples/displace (a design
//        reference only, D-60).
//
//   ember-run run build/ps2-debug/bin/displace-cube.elf
//   ember-run run build/ps2-debug/bin/displace-cube.elf -- --smoketest      # against its references
//   ember-run run build/ps2-debug/bin/displace-cube.elf --bless samples/displace-cube/references/ps2
//   build/pc-debug/bin/displace-cube [--smoketest]
//
// The scene: six displaced surfaces (renderer::create_displaced_surface), one a face, each of 8 x 8
// patches; ambientCG's Bricks113A on the faces across x and z and PavingStones138 on those across y,
// so the three in view show both. Each face's points come from ember-tex's bake of the material's
// height map (ember_add_displacement), whose heights fall to 0 at the face's edges, so the faces
// meet. bump-cube's warm point light orbits the cube over a cool fill and a sky/ground hemisphere;
// a glow sprite marks it. The stones' height pulses in and out, as maxsdk's does.
//
// Each frame, every face turned to the eye draws through VU1's Displace (displaced.vert on the PC),
// its points lit per vertex, then:
//   1. the colour map, Modulated by the point light (Opaque);
//   2. the relief (what the points leave out) through the face's palette, MultiplyDest;
//   3. the relief again, Add: the highlight, Modulated by the point light.
// The relief's normals are scaled to the frame's height (renderer::scale_relief) and lit into the
// face's palette (renderer::light_relief_palette) before it draws.
//
// Modes (pad L1/R1, or keys 1-4): Both (all three passes), Displaced (pass 1 only: the geometry
// lit per point), Bump (flat, with the material's whole normal map: bump-cube's picture), Wire (the
// strips as lines). Pad Up/Down (or the arrow keys): the level, 1, 2, 4 or 8 quads a patch side.
// Cross (or S) pauses the spin, Square (or L) the light, Triangle (or H) the height, Circle (or C)
// moves the eye close to the front face, where patches cross the near plane and VU1 clips them.
// --stats is on: the frame rate and times.
//
//   --smoketest   pins NTSC FIELD 32/32 + Z16 (640 x 448), ignores input and hides the frame times,
//                 then captures frame 60 (Both, level 8), 120 (Displaced, 4), 180 (Bump), 240 (Wire,
//                 2) and 300 (Both, 8, close: clipped patches) and compares each with
//                 references/<platform>/ (game::Smoketest). Logs "displace-cube: smoketest
//                 PASS|FAIL" and exits 1 on a failure, writing the capture and a diff picture to
//                 user/captures/. With --bless it writes new references.
// ================================================================================================

#include "ember/engine/game/game.hpp"
#include "ember/engine/game/smoketest.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/math/matrix.hpp"
#include "ember/engine/math/scalar.hpp"
#include "ember/engine/math/vector.hpp"
#include "ember/engine/renderer/displacement.hpp"
#include "ember/engine/renderer/lighting.hpp"
#include "ember/engine/renderer/material_image.hpp"
#include "ember/engine/renderer/palette_lighting.hpp"
#include "ember/engine/renderer/static_mesh_builder.hpp"
#include "ember/engine/sys/cmdline.hpp"
#include "ember/engine/sys/input/keyboard.hpp"
#include "ember/engine/sys/input/pads.hpp"
#include "ember/engine/sys/input/replay.hpp"

#include "displacement/bricks.displacement.hpp"
#include "displacement/paving_stones.displacement.hpp"
#include "material/bricks.material.hpp"
#include "material/paving_stones.material.hpp"

using namespace ember;
using namespace ember::renderer;
using sys::input::Key;
using sys::input::PadButton;

namespace
{

constexpr f32 kHalfExtent = 1.0f;
constexpr f32 kMaxHeight = 0.12f; // at a point's height 1: ember-tex's DEPTH (0.06) of the side
constexpr u32 kMaterials = 2;
constexpr u32 kGlowSize = 128;      // Indexed8 is at least 128 wide (PSMT8 TBW is even)
constexpr f32 kGlowPixels = 120.0f; // the glow sprite's size at a distance of 4
constexpr f32 kTicksPerSecond = 60.0f;
constexpr Color kBackground = Color::opaque(10, 12, 20);
constexpr Vec3 kEye = { 0.0f, 1.0f, 4.0f };

// The close eye, in the cube's model space: low over a corner of the +z face, looking across it
// towards the far corner with the face's normal up, so the face is a floor whose stones stand out
// against the far edges, and the stones below the eye are inside the near plane.
constexpr Vec3 kCloseEye = { -0.8f, -0.8f, 1.3f };
constexpr Vec3 kCloseTarget = { 0.2f, 0.2f, 1.0f };
constexpr Vec3 kCloseUp = { 0.0f, 0.0f, 1.0f };

// The height clock starts 4 s into maxsdk's pulse, with the stones well out.
constexpr u32 kHeightStartTicks = 240;

constexpr u32 kLevels[] = { 1, 2, 4, 8 };
constexpr u32 kLevelCount = sizeof(kLevels) / sizeof(kLevels[0]);

// The smoketest's frames.
constexpr u32 kSmoketestFrames[] = { 60, 120, 180, 240, 300 };

const MaterialImage* const kImages[kMaterials] = { &material::kBricks, &material::kPavingStones };
const DisplacementImage* const kDisplacements[kMaterials] = { &displacement::kBricks, &displacement::kPavingStones };

// The faces across x and z are bricks, those across y paving stones: the three in view show both.
constexpr u32 kFaceMaterial[kCubeFaces] = { 0, 0, 1, 1, 0, 0 };

enum class Mode : u8
{
    Both,
    Displaced,
    Bump,
    Wire,
    Count,
};

constexpr const char* kModeNames[] = { "Both", "Displaced", "Bump", "Wire" };
static_assert(sizeof(kModeNames) / sizeof(kModeNames[0]) == static_cast<u32>(Mode::Count));

// What the smoketest shows at a frame.
struct View
{
    Mode mode = Mode::Both;
    u32 level = 3; // into kLevels
    bool close = false;
};

View smoketest_view(u32 frame)
{
    if (frame < 90)
    {
        return { Mode::Both, 3, false };
    }
    if (frame < 150)
    {
        return { Mode::Displaced, 2, false };
    }
    if (frame < 210)
    {
        return { Mode::Bump, 3, false };
    }
    if (frame < 270)
    {
        return { Mode::Wire, 1, false };
    }
    return { Mode::Both, 3, true };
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
    Vec3 eye; // world space
    Lights lights;
    Vec3 light_position;
    Vec3 light_color;
    f32 height = 0.0f;
};

// Everything follows the three clocks (ticks of 1/60 s), so a frame number gives one picture.
Scene scene_at(u32 spin_ticks, u32 light_ticks, u32 height_ticks, bool close)
{
    const f32 spin = static_cast<f32>(spin_ticks) / kTicksPerSecond;
    const f32 orbit = static_cast<f32>(light_ticks) / kTicksPerSecond * 0.9f;
    const f32 pulse = static_cast<f32>(height_ticks) / kTicksPerSecond;

    Scene scene;
    scene.transform = rotation_x(spin * 0.31f) * rotation_y(spin * 0.53f);

    // The close eye rides with the cube, so it always faces the +z face.
    scene.eye = kEye;
    Vec3 target = {};
    Vec3 up = { 0.0f, 1.0f, 0.0f };
    if (close)
    {
        const Vec3 origin = transform_point({ 0.0f, 0.0f, 0.0f }, scene.transform);
        scene.eye = transform_point(kCloseEye, scene.transform);
        target = transform_point(kCloseTarget, scene.transform);
        up = transform_point(kCloseUp, scene.transform) - origin;
    }
    scene.camera.view = look_at(scene.eye, target, up);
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

    // maxsdk's pulse: out, held, back, a little flat, over about half a minute.
    scene.height = kMaxHeight * math::clamp(0.5f + 0.8f * math::sin(0.2f * pulse - 0.6f), 0.0f, 1.0f);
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

// `value` with two decimals ("0.12"), without printf's %f (it goes through double).
struct Hundredths
{
    u32 whole;
    u32 hundredths;
};

Hundredths hundredths(f32 value)
{
    const u32 total = static_cast<u32>(math::max(value, 0.0f) * 100.0f + 0.5f);
    return { total / 100, total % 100 };
}

} // namespace

class DisplaceCube final : public game::Game
{
public:
    game::Config config() const override
    {
        game::Config config;
        config.title = "Ember: displace-cube";
        config.width = 640;
        config.height = 448;
        config.user_folder = "displace-cube";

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
        if (!m_smoketest.init("displace-cube", kSmoketestFrames))
        {
            return false;
        }

        if (!m_smoketest.active())
        {
            m_pads.init();
            m_keyboard.init(); // PS2: before the embedded driver is released
        }

        make_glow();
        Renderer& r = renderer();

        for (u32 f = 0; f < kCubeFaces; ++f)
        {
            const TangentFrame frame = cube_face_frame(static_cast<CubeFace>(f));
            m_face[f] = r.create_displaced_surface(
                { kDisplacements[kFaceMaterial[f]], frame, frame.normal * kHalfExtent, kHalfExtent });
            m_face_palette[f] = r.create_palette();
            if (!m_face[f].is_valid() || !m_face_palette[f].is_valid())
            {
                return false;
            }
        }

        for (u32 i = 0; i < kMaterials; ++i)
        {
            const MaterialImage& image = *kImages[i];
            const DisplacementImage& displacement = *kDisplacements[i];
            if (image.normal_count > kPaletteColors || displacement.relief_normal_count > kPaletteColors)
            {
                log::error(log::Channel::Game, "displace-cube: %s has too many normals", image.name);
                return false;
            }
            m_colour[i] = r.create_texture({ image.color_format, image.width, image.height, image.color_indices });
            m_normal[i] = r.create_texture({ image.normal_format, image.width, image.height, image.normal_indices });
            m_relief[i] = r.create_texture(
                { displacement.relief_format, displacement.size, displacement.size, displacement.relief_indices });
            m_colour_palette[i] =
                r.create_palette(std::span<const PaletteColor, kPaletteColors>{ image.color_palette, kPaletteColors });
            if (!m_colour[i].is_valid() || !m_normal[i].is_valid() || !m_relief[i].is_valid() ||
                !m_colour_palette[i].is_valid())
            {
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
            m_view = smoketest_view(m_frame);
        }
        else
        {
            read_input();
        }

        m_spin_ticks += m_spin_paused ? 0u : 1u;
        m_light_ticks += m_light_paused ? 0u : 1u;
        m_height_ticks += m_height_paused ? 0u : 1u;
    }

    void render(Renderer& renderer) override
    {
        switch (m_smoketest.frame(renderer, m_frame))
        {
        case game::SmoketestStatus::Passed: request_quit(0); break;
        case game::SmoketestStatus::Failed: request_quit(1); break;
        default: break;
        }

        const Scene scene = scene_at(m_spin_ticks, m_light_ticks, m_height_ticks, m_view.close);
        renderer.set_clear_color(kBackground);
        renderer.set_camera(scene.camera);
        renderer.set_lights(scene.lights);

        const ModelLights lights = to_model_space(scene.lights, scene.transform);
        const Mat4 to_model = inverse_affine(scene.transform);
        const Vec3 eye = transform_point(scene.eye, to_model);

        Displacement displacement;
        displacement.height = m_view.mode == Mode::Bump ? 0.0f : scene.height;
        displacement.quads = static_cast<u8>(kLevels[m_view.level]);
        displacement.wire = m_view.mode == Mode::Wire;

        m_faces_drawn = 0;
        for (u32 f = 0; f < kCubeFaces; ++f)
        {
            const CubeFace face = static_cast<CubeFace>(f);
            const TangentFrame frame = cube_face_frame(face);
            const Vec3 centre = frame.normal * kHalfExtent;
            if (dot(frame.normal, eye - centre) <= 0.0f)
            {
                continue; // turned away: neither lit nor drawn
            }

            if (m_view.mode == Mode::Both || m_view.mode == Mode::Bump)
            {
                light_face(renderer, f, lights, frame, centre, eye, scene.height);
            }
            renderer.draw_displaced_surface(m_face[f], scene.transform, material(f), displacement);
            ++m_faces_drawn;
        }

        draw_glow(renderer, scene, to_model, eye);
        draw_overlay(renderer, scene.height);
    }

    void shutdown() override
    {
        Renderer& r = renderer();
        for (u32 f = 0; f < kCubeFaces; ++f)
        {
            r.destroy_displaced_surface(m_face[f]);
            r.destroy_palette(m_face_palette[f]);
        }
        for (u32 i = 0; i < kMaterials; ++i)
        {
            r.destroy_texture(m_colour[i]);
            r.destroy_texture(m_normal[i]);
            r.destroy_texture(m_relief[i]);
            r.destroy_palette(m_colour_palette[i]);
        }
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
        u32 mode = static_cast<u32>(m_view.mode);

        if (pad.was_pressed(PadButton::R1))
        {
            mode = (mode + 1) % kModes;
        }
        if (pad.was_pressed(PadButton::L1))
        {
            mode = (mode + kModes - 1) % kModes;
        }
        constexpr Key kModeKeys[] = { Key::Digit1, Key::Digit2, Key::Digit3, Key::Digit4 };
        static_assert(sizeof(kModeKeys) / sizeof(kModeKeys[0]) == kModes);
        for (u32 i = 0; i < kModes; ++i)
        {
            mode = m_keyboard.was_pressed(kModeKeys[i]) ? i : mode;
        }
        m_view.mode = static_cast<Mode>(mode);

        if ((pad.was_pressed(PadButton::Up) || m_keyboard.was_pressed(Key::Up)) && m_view.level + 1 < kLevelCount)
        {
            ++m_view.level;
        }
        if ((pad.was_pressed(PadButton::Down) || m_keyboard.was_pressed(Key::Down)) && m_view.level > 0)
        {
            --m_view.level;
        }

        if (pad.was_pressed(PadButton::Cross) || m_keyboard.was_pressed(Key::S))
        {
            m_spin_paused = !m_spin_paused;
        }
        if (pad.was_pressed(PadButton::Square) || m_keyboard.was_pressed(Key::L))
        {
            m_light_paused = !m_light_paused;
        }
        if (pad.was_pressed(PadButton::Triangle) || m_keyboard.was_pressed(Key::H))
        {
            m_height_paused = !m_height_paused;
        }
        if (pad.was_pressed(PadButton::Circle) || m_keyboard.was_pressed(Key::C))
        {
            m_view.close = !m_view.close;
        }
    }

    // The face's palette: its relief's normals at this frame's height (Both), or the material's
    // whole normal map (Bump, the surface flat), lit for the face.
    void light_face(Renderer& renderer, u32 face, const ModelLights& lights, const TangentFrame& frame,
                    const Vec3& centre, const Vec3& eye, f32 height)
    {
        const u32 index = kFaceMaterial[face];
        PaletteColor palette[kPaletteColors];
        if (m_view.mode == Mode::Bump)
        {
            const MaterialImage& image = *kImages[index];
            light_relief_palette(lights, frame, centre, eye, { image.normals, image.normal_count }, m_lighting,
                                 palette);
        }
        else
        {
            const DisplacementImage& image = *kDisplacements[index];
            Vec3 normals[kPaletteColors];
            const std::span<const Vec3> relief{ image.relief_normals, image.relief_normal_count };
            scale_relief(relief, relief_scale(image, height, kHalfExtent), normals);
            light_relief_palette(lights, frame, centre, eye, { normals, relief.size() }, m_lighting, palette);
        }
        renderer.update_palette(m_face_palette[face], palette);
    }

    Material material(u32 face) const
    {
        const u32 index = kFaceMaterial[face];

        Material material;
        material.color = Color::opaque(255, 255, 255);
        if (m_view.mode == Mode::Wire)
        {
            return material; // no pass: the lit colour, as lines
        }

        MaterialPass colour;
        colour.texture = m_colour[index];
        colour.palette = m_colour_palette[index];
        colour.filter = TextureFilter::Bilinear;
        material.passes.push_back(colour);
        if (m_view.mode == Mode::Displaced)
        {
            return material;
        }

        const TextureId relief = m_view.mode == Mode::Bump ? m_normal[index] : m_relief[index];

        MaterialPass shade;
        shade.texture = relief;
        shade.palette = m_face_palette[face];
        shade.blend = PassBlend::MultiplyDest;
        material.passes.push_back(shade);

        MaterialPass highlight;
        highlight.texture = relief;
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

    void draw_overlay(Renderer& renderer, f32 height)
    {
        const u32 quads = kLevels[m_view.level];
        const u32 triangles = m_faces_drawn * kDisplacementPatches * kDisplacementPatches * 2 * quads * quads;
        const Hundredths shown = hundredths(m_view.mode == Mode::Bump ? 0.0f : height);

        const f32 bottom = static_cast<f32>(renderer.height()) - 24.0f;
        renderer.canvas().text(renderer.debug_font(), { 8.0f, bottom }, Color::opaque(235, 235, 235), 1,
                               "displace-cube  %s  level %u  %u tris  height %u.%02u%s  frame %u",
                               kModeNames[static_cast<u32>(m_view.mode)], quads, triangles, shown.whole,
                               shown.hundredths, m_view.close ? "  close" : "", m_frame);
        if (!m_smoketest.active())
        {
            renderer.canvas().text(renderer.debug_font(), { 8.0f, bottom - 18.0f }, Color::opaque(170, 175, 190), 1,
                                   "L1/R1 1-4: mode  Up/Down: level  X/S: spin%s  []/L: light%s  /\\/H: height%s  "
                                   "O/C: close",
                                   m_spin_paused ? "*" : "", m_light_paused ? "*" : "", m_height_paused ? "*" : "");
        }
    }

    DisplacedSurfaceId m_face[kCubeFaces];
    PaletteId m_face_palette[kCubeFaces];
    TextureId m_colour[kMaterials];
    TextureId m_normal[kMaterials];
    TextureId m_relief[kMaterials];
    PaletteId m_colour_palette[kMaterials];
    TextureId m_glow;
    PaletteId m_glow_palette;
    ReliefLighting m_lighting;

    game::Smoketest m_smoketest;
    sys::input::Pads m_pads;
    sys::input::Keyboard m_keyboard;
    sys::input::InputReplay m_replay{ &m_pads, &m_keyboard };

    View m_view;
    u32 m_frame = 0;
    u32 m_faces_drawn = 0;
    u32 m_spin_ticks = 0;
    u32 m_light_ticks = 0;
    u32 m_height_ticks = kHeightStartTicks;
    bool m_spin_paused = false;
    bool m_light_paused = false;
    bool m_height_paused = false;
};

EMBER_IMPL_GAME_MAIN(DisplaceCube)
