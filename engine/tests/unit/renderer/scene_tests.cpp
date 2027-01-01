// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: scene_tests.cpp
// Brief: Static meshes through renderer::Renderer on both platforms (R3, D-63), each frame
//        captured and probed: a lit quad against renderer/lighting.hpp's reference; depth, the
//        nearer quad winning in either order; each pass blend over what the first pass drew; a
//        second pass landing only where the first did; the canvas over 3D; three two-texture
//        draws needing more texture VRAM than 32/32 holds. Displaced surfaces (R6, D-66): the
//        refusals, and a surface lit as the reference and moved out by its height. The PC runs
//        headless and skips without a Vulkan device.
// ================================================================================================

#include "ember/engine/log.hpp"
#include "ember/engine/math/matrix.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/renderer/displacement_image.hpp"
#include "ember/engine/renderer/lighting.hpp"
#include "ember/engine/renderer/renderer.hpp"
#include "ember/engine/sys/window.hpp"
#include "ember/engine/test/test.hpp"
#include "ember/engine/tests/unit/renderer/displacement_fixture.hpp"

#if EMBER_PLATFORM_PC
    #include "ember/engine/pc/gfx/vk/device.hpp"
#endif // EMBER_PLATFORM_PC

#include <cstring>

using namespace ember;
using namespace ember::renderer;

namespace
{

static Renderer s_renderer;
static sys::Window s_window;
static test_fixtures::TestDisplacement s_displacement;

constexpr Color kBackground = Color::opaque(20, 30, 40);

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

// A renderer for one test: NTSC 32/32 with 16-bit depth (on PS2, 162 pages of texture VRAM), or
// without depth.
struct Session
{
    bool ok = false;

    explicit Session(DepthFormat depth = DepthFormat::Depth16)
    {
        Config config;
        config.display.standard = VideoStandard::Ntsc;
        config.display.depth_format = depth;
#if EMBER_PLATFORM_PC
        config.gpu_validation = true;
#endif // EMBER_PLATFORM_PC
        ok = s_renderer.init(config, s_window);
    }

    ~Session() { s_renderer.shutdown(); }
};

// A unit quad facing +z at depth `z`, centred on (x, y), its colour white, uv 0 to 1.
struct Quad
{
    StaticMeshId mesh;

    Quad(f32 x, f32 y, f32 z, f32 width)
    {
        const f32 h = width * 0.5f;
        const StaticMeshVertex vertices[4] = {
            { { x - h, y + h, z }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f } },
            { { x - h, y - h, z }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f } },
            { { x + h, y + h, z }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f } },
            { { x + h, y - h, z }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 1.0f } },
        };
        const u16 indices[6] = { 0, 1, 2, 2, 1, 3 };
        mesh = s_renderer.create_static_mesh({ vertices, indices });
    }

    ~Quad() { s_renderer.destroy_static_mesh(mesh); }
};

// The camera at the origin looking down -z; lit evenly by `level` (sky and ground alike).
Camera camera()
{
    Camera camera;
    camera.fov_y = 1.0f;
    camera.near_z = 0.5f;
    camera.far_z = 20.0f;
    return camera;
}

Lights even_light(f32 level)
{
    Lights lights;
    lights.sky = { level, level, level };
    lights.ground = { level, level, level };
    lights.directional = {};
    return lights;
}

// Where a world point lands in the capture.
struct Pixel
{
    u32 x;
    u32 y;
};

Pixel pixel_of(const Vec3& point, const Image& capture)
{
    const Camera c = camera();
    const Mat4 view_projection = c.view * perspective(c.fov_y, s_renderer.display_aspect(), c.near_z, c.far_z);
    const Vec4 clip = project(point, view_projection);
    return { static_cast<u32>((clip.x / clip.w * 0.5f + 0.5f) * static_cast<f32>(capture.width)),
             static_cast<u32>((clip.y / clip.w * 0.5f + 0.5f) * static_cast<f32>(capture.height)) };
}

struct Rgb
{
    u32 r;
    u32 g;
    u32 b;
};

bool near(const Image& image, Pixel at, Rgb want, u32 tolerance = 3)
{
    const u8* p = image.pixels().data() + (static_cast<usize>(at.y) * image.width + at.x) * 3;
    const auto close = [tolerance](u32 a, u32 b)
    {
        return (a > b ? a - b : b - a) <= tolerance;
    };
    const bool match = close(p[0], want.r) && close(p[1], want.g) && close(p[2], want.b);
    if (!match)
    {
        log::warning(log::Channel::Renderer, "pixel %u,%u is %u,%u,%u, not %u,%u,%u", at.x, at.y, p[0], p[1], p[2],
                     want.r, want.g, want.b);
    }
    return match;
}

template<typename Draw>
void frame(Image& capture, const Lights& lights, Draw draw)
{
    s_renderer.begin_frame();
    s_renderer.set_clear_color(kBackground);
    s_renderer.set_camera(camera());
    s_renderer.set_lights(lights);
    draw();
    s_renderer.request_capture(capture);
    s_renderer.end_frame();
}

// A material of untextured passes: the first opaque, then `blend` (with `fix`) if not Opaque.
Material untextured(Color color, PassBlend second = PassBlend::Opaque, u8 fix = 128)
{
    Material material;
    material.color = color;
    material.passes.push_back(MaterialPass{});
    if (second != PassBlend::Opaque)
    {
        MaterialPass pass;
        pass.blend = second;
        pass.fix = fix;
        material.passes.push_back(pass);
    }
    return material;
}

// The lit colour of the quads (normal +z) under even_light(level), for a material colour.
Rgb lit(f32 level, Color material)
{
    const GsColor c = shade({ level, level, level }, Color::opaque(255, 255, 255), material);
    return { c.r, c.g, c.b };
}

u32 clamp_255(u32 value)
{
    return value > 255 ? 255 : value;
}

} // namespace

EMBER_TEST(Scene, LitQuadIsTheReferenceColour)
{
    if (!available("Scene.LitQuadIsTheReferenceColour"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    // A directional light at 60 degrees and a point light in front, over an ambient.
    Lights lights = even_light(0.2f);
    lights.direction = normalize(Vec3{ 0.0f, -0.8660254f, -0.5f });
    lights.directional = { 0.5f, 0.6f, 0.7f };
    lights.points.push_back({ { 0.3f, 0.2f, -1.5f }, 3.0f, { 0.6f, 0.3f, 0.1f } });
    const Color material = Color::opaque(240, 200, 160);

    Quad quad{ 0.0f, 0.0f, -3.0f, 1.0f };
    EMBER_REQUIRE(quad.mesh.is_valid());

    Image capture;
    frame(capture, lights, [&] { s_renderer.draw_static_mesh(quad.mesh, Mat4::identity(), untextured(material)); });
    EMBER_REQUIRE(capture.valid());

    // Each corner as the reference lights it (the corner pixels a little inside).
    const ModelLights model = to_model_space(lights, Mat4::identity());
    const Vec3 corners[4] = { { -0.45f, 0.45f, -3.0f },
                              { 0.45f, 0.45f, -3.0f },
                              { -0.45f, -0.45f, -3.0f },
                              { 0.45f, -0.45f, -3.0f } };
    for (const Vec3& corner : corners)
    {
        const GsColor want =
            shade(light_vertex(model, corner, { 0.0f, 0.0f, 1.0f }), Color::opaque(255, 255, 255), material);
        EMBER_CHECK(near(capture, pixel_of(corner, capture), { want.r, want.g, want.b }, 6));
    }
    EMBER_CHECK(near(capture, { 4, 4 }, { kBackground.r, kBackground.g, kBackground.b }));
}

EMBER_TEST(Scene, NearerQuadWinsEitherOrder)
{
    if (!available("Scene.NearerQuadWinsEitherOrder"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    Quad far_quad{ 0.0f, 0.0f, -4.0f, 1.4f };
    Quad near_quad{ 0.3f, 0.0f, -3.0f, 0.6f };
    EMBER_REQUIRE(far_quad.mesh.is_valid() && near_quad.mesh.is_valid());
    const Color red = Color::opaque(255, 0, 0);
    const Color green = Color::opaque(0, 255, 0);

    for (u32 order = 0; order < 2; ++order)
    {
        Image capture;
        frame(capture, even_light(1.0f),
              [&]
              {
                  if (order == 0)
                  {
                      s_renderer.draw_static_mesh(far_quad.mesh, Mat4::identity(), untextured(red));
                      s_renderer.draw_static_mesh(near_quad.mesh, Mat4::identity(), untextured(green));
                  }
                  else
                  {
                      s_renderer.draw_static_mesh(near_quad.mesh, Mat4::identity(), untextured(green));
                      s_renderer.draw_static_mesh(far_quad.mesh, Mat4::identity(), untextured(red));
                  }
              });
        EMBER_REQUIRE(capture.valid());
        EMBER_CHECK(near(capture, pixel_of({ 0.3f, 0.0f, -3.0f }, capture), lit(1.0f, green)));
        EMBER_CHECK(near(capture, pixel_of({ -0.5f, 0.0f, -4.0f }, capture), lit(1.0f, red)));
    }
}

EMBER_TEST(Scene, PassBlendsCombineAsTheGs)
{
    if (!available("Scene.PassBlendsCombineAsTheGs"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    Quad quad{ 0.0f, 0.0f, -3.0f, 1.0f };
    EMBER_REQUIRE(quad.mesh.is_valid());
    const Vec3 centre = { 0.0f, 0.0f, -3.0f };

    // The material's alpha is half (64 in the GS scale): MultiplyDest halves the first pass.
    const Color half = Color::translucent(200, 120, 60, 0.5f);
    const Rgb base = lit(1.0f, half);
    Image capture;
    frame(capture, even_light(1.0f),
          [&] { s_renderer.draw_static_mesh(quad.mesh, Mat4::identity(), untextured(half, PassBlend::MultiplyDest)); });
    EMBER_REQUIRE(capture.valid());
    const GsColor alpha = shade({ 1.0f, 1.0f, 1.0f }, Color::opaque(255, 255, 255), half);
    EMBER_CHECK(near(capture, pixel_of(centre, capture),
                     { base.r * alpha.a / 128, base.g * alpha.a / 128, base.b * alpha.a / 128 }));

    // Add, FIX 0.5: the first pass and half of it again.
    const Color opaque = Color::opaque(200, 120, 60);
    const Rgb solid = lit(1.0f, opaque);
    frame(capture, even_light(1.0f),
          [&] { s_renderer.draw_static_mesh(quad.mesh, Mat4::identity(), untextured(opaque, PassBlend::Add, 64)); });
    EMBER_REQUIRE(capture.valid());
    EMBER_CHECK(
        near(capture, pixel_of(centre, capture),
             { clamp_255(solid.r + solid.r / 2), clamp_255(solid.g + solid.g / 2), clamp_255(solid.b + solid.b / 2) }));

    // Alpha, a single pass at half over the background: halfway between them.
    Material translucent;
    translucent.color = half;
    MaterialPass pass;
    pass.blend = PassBlend::Alpha;
    translucent.passes.push_back(pass);
    frame(capture, even_light(1.0f), [&] { s_renderer.draw_static_mesh(quad.mesh, Mat4::identity(), translucent); });
    EMBER_REQUIRE(capture.valid());
    const auto mix = [&](u32 source, u32 dest)
    {
        return source >= dest ? dest + (source - dest) * alpha.a / 128 : dest - (dest - source) * alpha.a / 128;
    };
    EMBER_CHECK(near(capture, pixel_of(centre, capture),
                     { mix(base.r, kBackground.r), mix(base.g, kBackground.g), mix(base.b, kBackground.b) }));
}

EMBER_TEST(Scene, SecondPassLandsOnlyOnTheFirst)
{
    if (!available("Scene.SecondPassLandsOnlyOnTheFirst"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    // A nearer green quad over the left of a two-pass quad (opaque, then Add FIX 1.0) drawn after
    // it: where the green is, neither pass draws; on the right both do.
    Quad cover{ -0.3f, 0.0f, -2.5f, 0.5f };
    Quad quad{ 0.0f, 0.0f, -3.0f, 1.2f };
    EMBER_REQUIRE(cover.mesh.is_valid() && quad.mesh.is_valid());
    const Color green = Color::opaque(0, 255, 0);
    const Color colour = Color::opaque(100, 60, 30);

    Image capture;
    frame(capture, even_light(1.0f),
          [&]
          {
              s_renderer.draw_static_mesh(cover.mesh, Mat4::identity(), untextured(green));
              s_renderer.draw_static_mesh(quad.mesh, Mat4::identity(), untextured(colour, PassBlend::Add, 128));
          });
    EMBER_REQUIRE(capture.valid());

    const Rgb once = lit(1.0f, colour);
    EMBER_CHECK(near(capture, pixel_of({ -0.3f, 0.0f, -2.5f }, capture), lit(1.0f, green)));
    EMBER_CHECK(near(capture, pixel_of({ 0.4f, 0.0f, -3.0f }, capture),
                     { clamp_255(once.r * 2), clamp_255(once.g * 2), clamp_255(once.b * 2) }));
}

EMBER_TEST(Scene, DepthlessDrawsPaintInOrder)
{
    if (!available("Scene.DepthlessDrawsPaintInOrder"))
    {
        return;
    }
    Session session{ DepthFormat::None };
    EMBER_REQUIRE(session.ok);

    // Without a depth buffer (D-72) the later draw wins wherever both reach, nearer or not: the
    // far red quad drawn second covers the near green one.
    Quad far_quad{ 0.0f, 0.0f, -4.0f, 1.4f };
    Quad near_quad{ 0.3f, 0.0f, -3.0f, 0.6f };
    EMBER_REQUIRE(far_quad.mesh.is_valid() && near_quad.mesh.is_valid());
    const Color red = Color::opaque(255, 0, 0);
    const Color green = Color::opaque(0, 255, 0);

    for (u32 order = 0; order < 2; ++order)
    {
        Image capture;
        frame(capture, even_light(1.0f),
              [&]
              {
                  const StaticMeshId first = order == 0 ? far_quad.mesh : near_quad.mesh;
                  const StaticMeshId second = order == 0 ? near_quad.mesh : far_quad.mesh;
                  s_renderer.draw_static_mesh(first, Mat4::identity(), untextured(order == 0 ? red : green));
                  s_renderer.draw_static_mesh(second, Mat4::identity(), untextured(order == 0 ? green : red));
              });
        EMBER_REQUIRE(capture.valid());
        const Pixel at = pixel_of({ 0.3f, 0.0f, -3.0f }, capture);
        EMBER_CHECK(near(capture, at, lit(1.0f, order == 0 ? green : red)));
        EMBER_CHECK(near(capture, pixel_of({ -0.5f, 0.0f, -4.0f }, capture), lit(1.0f, red)));
    }

    // A two-pass material (opaque, then Add FIX 1.0) drawn over a nearer quad: both passes land on
    // its own pixels, the cover's included, since nothing tests depth between them.
    Quad cover{ -0.3f, 0.0f, -2.5f, 0.5f };
    Quad quad{ 0.0f, 0.0f, -3.0f, 1.2f };
    EMBER_REQUIRE(cover.mesh.is_valid() && quad.mesh.is_valid());
    const Color colour = Color::opaque(100, 60, 30);
    Image capture;
    frame(capture, even_light(1.0f),
          [&]
          {
              s_renderer.draw_static_mesh(cover.mesh, Mat4::identity(), untextured(green));
              s_renderer.draw_static_mesh(quad.mesh, Mat4::identity(), untextured(colour, PassBlend::Add, 128));
          });
    EMBER_REQUIRE(capture.valid());
    const Rgb once = lit(1.0f, colour);
    const Rgb twice = { clamp_255(once.r * 2), clamp_255(once.g * 2), clamp_255(once.b * 2) };
    EMBER_CHECK(near(capture, pixel_of({ -0.3f, 0.0f, -3.0f }, capture), twice));
    EMBER_CHECK(near(capture, pixel_of({ 0.4f, 0.0f, -3.0f }, capture), twice));
}

EMBER_TEST(Scene, CanvasDrawsOverThreeD)
{
    if (!available("Scene.CanvasDrawsOverThreeD"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    Quad quad{ 0.0f, 0.0f, -2.0f, 2.0f };
    EMBER_REQUIRE(quad.mesh.is_valid());

    Image capture;
    frame(capture, even_light(1.0f),
          [&]
          {
              s_renderer.draw_static_mesh(quad.mesh, Mat4::identity(), untextured(Color::opaque(255, 0, 0)));
              s_renderer.canvas().rect({ 300.0f, 200.0f, 40.0f, 40.0f }, Color::opaque(0, 0, 255));
          });
    EMBER_REQUIRE(capture.valid());

    // The rect is drawn over the quad's pixels, which have depth: 2D is never depth tested.
    EMBER_CHECK(near(capture, { 320, 220 }, { 0, 0, 255 }));
    EMBER_CHECK(near(capture, pixel_of({ 0.6f, 0.0f, -2.0f }, capture), lit(1.0f, Color::opaque(255, 0, 0))));
}

EMBER_TEST(Scene, TwoTextureDrawsKeepBothTextures)
{
    if (!available("Scene.TwoTextureDrawsKeepBothTextures"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    // Six 512 x 512 indexed textures (192 pages against 32/32's 162, less the CLUT slots), each
    // all one index of its own, through one palette: three quads of two passes each, colour map
    // (Modulate) then a second map added over it (Decal). A texture lost mid-draw shows as another
    // texture's colour.
    constexpr u32 kSide = 512;
    constexpr u32 kCount = 6;
    mem::UniquePtr<u8[]> pixels[kCount];
    TextureId textures[kCount];
    for (u32 i = 0; i < kCount; ++i)
    {
        pixels[i] = mem::make_unique<u8[]>(mem::Tag::Tests, kSide * kSide, mem::Alignment::Align64);
        std::memset(pixels[i].get(), static_cast<int>(i + 1), kSide * kSide);
        textures[i] =
            s_renderer.create_texture({ TextureFormat::Indexed8, kSide, kSide, { pixels[i].get(), kSide * kSide } });
        EMBER_REQUIRE(textures[i].is_valid());
    }

    // Entry i: the colour map's colours (odd entries) and the added ones (even), apart enough
    // that a wrong one shows.
    PaletteColor colors[kPaletteColors] = {};
    const PaletteColor entries[kCount] = { { 120, 20, 20, 0x80 }, { 0, 40, 0, 0x80 },    { 20, 120, 20, 0x80 },
                                           { 0, 0, 40, 0x80 },    { 20, 20, 120, 0x80 }, { 40, 0, 0, 0x80 } };
    for (u32 i = 0; i < kCount; ++i)
    {
        colors[i + 1] = entries[i];
    }
    const PaletteId palette = s_renderer.create_palette(colors);
    EMBER_REQUIRE(palette.is_valid());

    Quad quads[3] = { { -1.2f, 0.0f, -4.0f, 1.0f }, { 0.0f, 0.0f, -4.0f, 1.0f }, { 1.2f, 0.0f, -4.0f, 1.0f } };
    Image capture;
    frame(capture, even_light(1.0f),
          [&]
          {
              for (u32 q = 0; q < 3; ++q)
              {
                  Material material;
                  MaterialPass colour;
                  colour.texture = textures[2 * q];
                  colour.palette = palette;
                  material.passes.push_back(colour);
                  MaterialPass added = colour;
                  added.texture = textures[2 * q + 1];
                  added.function = TextureFunction::Decal;
                  added.blend = PassBlend::Add;
                  material.passes.push_back(added);
                  s_renderer.draw_static_mesh(quads[q].mesh, Mat4::identity(), material);
              }
          });
    EMBER_REQUIRE(capture.valid());

    // Modulate by the lit white (128): the colour map as it is; plus the added map.
    for (u32 q = 0; q < 3; ++q)
    {
        const PaletteColor a = entries[2 * q];
        const PaletteColor b = entries[2 * q + 1];
        const Vec3 centre = { -1.2f + 1.2f * static_cast<f32>(q), 0.0f, -4.0f };
        EMBER_CHECK(near(capture, pixel_of(centre, capture),
                         { clamp_255(a.r + b.r), clamp_255(a.g + b.g), clamp_255(a.b + b.b) }));
    }

    for (const TextureId texture : textures)
    {
        s_renderer.destroy_texture(texture);
    }
    s_renderer.destroy_palette(palette);
}

// ------------------------------------------------------------------------------------------------
// Displaced surfaces

namespace
{

f32 level_height(f32 /*u*/, f32 /*v*/)
{
    return 1.0f;
}

// A square facing +z (the camera), `half_extent` either side of `centre`.
DisplacedSurfaceDesc facing_camera(const Vec3& centre, f32 half_extent)
{
    const TangentFrame frame = { { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };
    return { &s_displacement.image, frame, centre, half_extent };
}

} // namespace

EMBER_TEST(Scene, DisplacedSurfaceRefusesMalformedImages)
{
    if (!available("Scene.DisplacedSurfaceRefusesMalformedImages"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);
    s_displacement.build(level_height, 0.0f, 0.0f, 1.0f);

    DisplacedSurfaceDesc desc = facing_camera({ 0.0f, 0.0f, -3.0f }, 0.5f);
    desc.image = nullptr;
    EMBER_CHECK(!s_renderer.create_displaced_surface(desc).is_valid());

    desc = facing_camera({ 0.0f, 0.0f, -3.0f }, 0.0f);
    EMBER_CHECK(!s_renderer.create_displaced_surface(desc).is_valid());

    DisplacementImage short_level = s_displacement.image;
    short_level.levels[2] = short_level.levels[2].first(10);
    desc = facing_camera({ 0.0f, 0.0f, -3.0f }, 0.5f);
    desc.image = &short_level;
    EMBER_CHECK(!s_renderer.create_displaced_surface(desc).is_valid());

    const DisplacedSurfaceId good = s_renderer.create_displaced_surface(facing_camera({ 0.0f, 0.0f, -3.0f }, 0.5f));
    EMBER_CHECK(good.is_valid());
    s_renderer.destroy_displaced_surface(good);
    EMBER_CHECK(!s_renderer.displaced_surface_valid(good));
}

EMBER_TEST(Scene, DisplacedSurfaceIsLitAndMovedOut)
{
    if (!available("Scene.DisplacedSurfaceIsLitAndMovedOut"))
    {
        return;
    }
    Session session;
    EMBER_REQUIRE(session.ok);

    // Every point at height 1, so the whole surface moves towards the camera by the draw's height.
    s_displacement.build(level_height, 0.0f, 0.0f, 1.0f);
    const DisplacedSurfaceId surface = s_renderer.create_displaced_surface(facing_camera({ 0.0f, 0.0f, -3.0f }, 0.5f));
    EMBER_REQUIRE(surface.is_valid());

    const Color material = Color::opaque(200, 150, 100);
    const f32 level = 0.6f;
    const Rgb background = { kBackground.r, kBackground.g, kBackground.b };

    // A point just outside the surface at its own depth: at 2.5 its picture is 3 / 2.5 times larger,
    // so the same pixel is inside it once it is moved out by 0.5.
    const Vec3 outside = { 0.55f, 0.0f, -3.0f };
    for (const f32 height : { 0.0f, 0.5f })
    {
        Displacement displacement;
        displacement.height = height;
        displacement.quads = 4;

        Image capture;
        frame(capture, even_light(level), [&]
              { s_renderer.draw_displaced_surface(surface, Mat4::identity(), untextured(material), displacement); });
        EMBER_REQUIRE(capture.valid());

        EMBER_CHECK(near(capture, pixel_of({ 0.0f, 0.0f, -3.0f }, capture), lit(level, material)));
        EMBER_CHECK(near(capture, pixel_of(outside, capture), height > 0.0f ? lit(level, material) : background));
    }

    s_renderer.destroy_displaced_surface(surface);
}
