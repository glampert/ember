// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: palette_lighting_tests.cpp
// Brief: light_relief_palette (renderer/palette_lighting.hpp): the relief's ratio and clamp, the
//        highlight, and the tangent space the lights are moved into.
// ================================================================================================

#include "ember/engine/math/scalar.hpp"
#include "ember/engine/math/vector.hpp"
#include "ember/engine/renderer/palette_lighting.hpp"
#include "ember/engine/renderer/static_mesh_builder.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;
using namespace ember::renderer;

namespace
{

// A grey hemisphere (sky = ground, so the ambient does not depend on the normal) and one white
// point light at `light`, its radius large enough that the falloff stays near 1.
ModelLights scene(f32 ambient, const Vec3& light)
{
    ModelLights lights = {};
    lights.up = { 0.0f, 1.0f, 0.0f };
    lights.ground = { ambient, ambient, ambient };
    lights.sky_delta = {};
    lights.to_light = { 0.0f, 1.0f, 0.0f };
    lights.directional = {};
    lights.points[0].position = light;
    lights.points[0].inv_radius_sq = 1.0f / (100.0f * 100.0f);
    lights.points[0].color = { 1.0f, 1.0f, 1.0f };
    return lights;
}

// The +z face's frame: tangent space is model space.
constexpr TangentFrame kIdentity = { { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };

// A unit normal tilted from the surface's (0, 0, 1) by (x, y).
Vec3 tilted(f32 x, f32 y)
{
    return normalize(Vec3{ x, y, 1.0f });
}

} // namespace

EMBER_TEST(PaletteLighting, TheSurfacesOwnNormalIsExactly0x80)
{
    // On the +x face, whose tangent space is not model space, with the light off to one side: its
    // direction's tangent-space x (along -z) and z (along +x) differ, so taking the model-space
    // normal for the tangent-space one shows.
    const TangentFrame frame = cube_face_frame(CubeFace::PosX);
    const ModelLights lights = scene(0.2f, { 3.0f, 1.0f, -0.5f });
    const Vec3 normals[] = { { 0.0f, 0.0f, 1.0f } };

    PaletteColor out[kPaletteColors];
    light_relief_palette(lights, frame, { 1.0f, 0.0f, 0.0f }, { 5.0f, 0.5f, 0.5f }, normals, {}, out);
    EMBER_CHECK_EQ(out[0].a, 0x80);

    // Entries past the normals are flat and dark.
    EMBER_CHECK_EQ(out[1].a, 0x80);
    EMBER_CHECK_EQ(out[255].a, 0x80);
    EMBER_CHECK_EQ(out[255].r + out[255].g + out[255].b, 0);
}

EMBER_TEST(PaletteLighting, TurnedTowardsTheLightIsBrighter)
{
    // The light is up and to the +x side of the +z face's centre.
    const ModelLights lights = scene(0.2f, { 2.0f, 0.0f, 3.0f });
    const Vec3 normals[] = { tilted(0.5f, 0.0f), tilted(-0.5f, 0.0f), tilted(0.0f, 0.5f), tilted(0.0f, -0.5f) };

    PaletteColor out[kPaletteColors];
    light_relief_palette(lights, kIdentity, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, 6.0f }, normals, {}, out);
    EMBER_CHECK(out[0].a > 0x80);
    EMBER_CHECK(out[1].a < 0x80);

    // Across the light's direction, both tilts lose the same light.
    EMBER_CHECK(out[2].a < 0x80);
    EMBER_CHECK_EQ(out[2].a, out[3].a);
}

EMBER_TEST(PaletteLighting, FacingAwayFromTheLightGetsTheAmbientRatio)
{
    constexpr f32 kAmbient = 0.25f;
    const Vec3 light = { 2.0f, 0.0f, 3.0f };
    const ModelLights lights = scene(kAmbient, light);
    const Vec3 normals[] = { { -1.0f, 0.0f, 0.0f } }; // the light is at +x

    PaletteColor out[kPaletteColors];
    light_relief_palette(lights, kIdentity, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, 6.0f }, normals, {}, out);

    // The flat normal gets the ambient and the light's cosine (times its falloff); this one only
    // the ambient. Luminance weights sum to 1, so grey's luminance is its value.
    const Vec3 d = light - Vec3{ 0.0f, 0.0f, 1.0f };
    const f32 falloff = 1.0f - length_squared(d) / (100.0f * 100.0f);
    const f32 flat = kAmbient + falloff * normalize(d).z;
    const f32 want = kAmbient / flat * 128.0f;
    EMBER_CHECK_NEAR(static_cast<f32>(out[0].a), want, 1.0f);

    // No highlight facing away.
    EMBER_CHECK_EQ(out[0].r + out[0].g + out[0].b, 0);
}

EMBER_TEST(PaletteLighting, TheReliefClampsAt0xFF)
{
    // A light grazing the surface and little ambient: the normal facing the light gets far more
    // than twice the flat normal's light.
    const ModelLights lights = scene(0.01f, { 10.0f, 0.0f, 1.2f });
    const Vec3 normals[] = { { 1.0f, 0.0f, 0.0f } };

    PaletteColor out[kPaletteColors];
    light_relief_palette(lights, kIdentity, { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, 6.0f }, normals, {}, out);
    EMBER_CHECK_EQ(out[0].a, 0xFF);
}

EMBER_TEST(PaletteLighting, TheHighlightPeaksAtTheHalfVector)
{
    const Vec3 centre = { 0.0f, 0.0f, 1.0f };
    const Vec3 light = { 3.0f, 0.0f, 4.0f };
    const Vec3 eye = { -3.0f, 0.0f, 4.0f };
    const ModelLights lights = scene(0.2f, light);

    // Symmetric light and eye: the half vector is the surface's normal.
    const Vec3 normals[] = { { 0.0f, 0.0f, 1.0f }, tilted(0.3f, 0.0f), tilted(-0.3f, 0.0f), tilted(0.0f, 0.3f) };

    ReliefLighting params;
    params.specular_power = 16;
    params.specular = 0.5f;
    PaletteColor out[kPaletteColors];
    light_relief_palette(lights, kIdentity, centre, eye, normals, params, out);

    // At the half vector: the light's colour (after falloff) times the cosine to the light, times
    // the strength, in 0 to 255.
    const Vec3 d = light - centre;
    const f32 falloff = 1.0f - length_squared(d) / (100.0f * 100.0f);
    const f32 want = falloff * normalize(d).z * 0.5f * 255.0f;
    EMBER_CHECK_NEAR(static_cast<f32>(out[0].r), want, 1.0f);
    EMBER_CHECK_EQ(out[0].r, out[0].g);
    EMBER_CHECK_EQ(out[0].g, out[0].b);

    for (u32 i = 1; i < 4; ++i)
    {
        EMBER_CHECK(out[i].r < out[0].r);
    }
}

EMBER_TEST(PaletteLighting, LightsMoveIntoTheFacesTangentSpace)
{
    // On the +x face the tangent (+u) is -z and the bitangent (up the image) is +y. A light off
    // the face towards -z brightens normals tilted along +tangent; one towards +y, along
    // +bitangent.
    const TangentFrame frame = cube_face_frame(CubeFace::PosX);
    const Vec3 centre = { 1.0f, 0.0f, 0.0f };
    const Vec3 eye = { 6.0f, 0.0f, 0.0f };
    const Vec3 normals[] = { tilted(0.5f, 0.0f), tilted(-0.5f, 0.0f), tilted(0.0f, 0.5f), tilted(0.0f, -0.5f) };
    PaletteColor out[kPaletteColors];

    light_relief_palette(scene(0.2f, { 3.0f, 0.0f, -2.0f }), frame, centre, eye, normals, {}, out);
    EMBER_CHECK(out[0].a > 0x80);
    EMBER_CHECK(out[1].a < 0x80);

    light_relief_palette(scene(0.2f, { 3.0f, 2.0f, 0.0f }), frame, centre, eye, normals, {}, out);
    EMBER_CHECK(out[2].a > 0x80);
    EMBER_CHECK(out[3].a < 0x80);
}
