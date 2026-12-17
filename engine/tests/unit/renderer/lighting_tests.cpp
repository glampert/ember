// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: lighting_tests.cpp
// Brief: The per-vertex lighting reference (renderer/lighting.hpp): each term, the lights moved
//        into a draw's model space, and the GS-scale colour.
// ================================================================================================

#include "ember/engine/math/matrix.hpp"
#include "ember/engine/math/vector.hpp"
#include "ember/engine/renderer/lighting.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;
using namespace ember::renderer;

namespace
{

// Lights with every term off but the one a test sets.
Lights dark()
{
    Lights lights;
    lights.sky = {};
    lights.ground = {};
    lights.directional = {};
    return lights;
}

void check_near(test::Context& ember_ctx, const Vec3& got, const Vec3& want)
{
    EMBER_CHECK_NEAR(got.x, want.x, 1e-4f);
    EMBER_CHECK_NEAR(got.y, want.y, 1e-4f);
    EMBER_CHECK_NEAR(got.z, want.z, 1e-4f);
}

} // namespace

EMBER_TEST(Lighting, AmbientBlendsGroundToSkyByTheNormal)
{
    Lights lights = dark();
    lights.sky = { 0.8f, 0.6f, 0.4f };
    lights.ground = { 0.2f, 0.1f, 0.0f };
    const ModelLights model = to_model_space(lights, Mat4::identity());

    check_near(ember_ctx, light_vertex(model, {}, { 0.0f, 1.0f, 0.0f }), lights.sky);
    check_near(ember_ctx, light_vertex(model, {}, { 0.0f, -1.0f, 0.0f }), lights.ground);
    check_near(ember_ctx, light_vertex(model, {}, { 1.0f, 0.0f, 0.0f }), { 0.5f, 0.35f, 0.2f }); // halfway
}

EMBER_TEST(Lighting, DirectionalLightsTheFacesTowardsIt)
{
    Lights lights = dark();
    lights.direction = { 0.0f, -1.0f, 0.0f }; // shining down
    lights.directional = { 1.0f, 0.5f, 0.25f };
    const ModelLights model = to_model_space(lights, Mat4::identity());

    check_near(ember_ctx, light_vertex(model, {}, { 0.0f, 1.0f, 0.0f }), lights.directional);
    check_near(ember_ctx, light_vertex(model, {}, { 0.0f, -1.0f, 0.0f }), {});
    const f32 c = 0.70710678f; // 45 degrees off
    check_near(ember_ctx, light_vertex(model, {}, { c, c, 0.0f }), lights.directional * c);
}

EMBER_TEST(Lighting, PointLightFallsOffToItsRadius)
{
    Lights lights = dark();
    lights.points.push_back({ { 0.0f, 0.0f, 2.0f }, 4.0f, { 1.0f, 1.0f, 1.0f } });
    const ModelLights model = to_model_space(lights, Mat4::identity());
    const Vec3 normal = { 0.0f, 0.0f, 1.0f };

    // 2 away, straight on: 1 - 4/16.
    check_near(ember_ctx, light_vertex(model, {}, normal), { 0.75f, 0.75f, 0.75f });
    // 3 away at (sqrt 5, 0, 0) under it: facing 2/3, falloff 1 - 9/16.
    const Vec3 side = { 2.2360680f, 0.0f, 0.0f };
    const f32 want = (2.0f / 3.0f) * (1.0f - 9.0f / 16.0f);
    check_near(ember_ctx, light_vertex(model, side, normal), { want, want, want });
    // Past the radius, or behind the surface: nothing.
    check_near(ember_ctx, light_vertex(model, { 0.0f, 0.0f, -3.0f }, normal), {});
    check_near(ember_ctx, light_vertex(model, {}, { 0.0f, 0.0f, -1.0f }), {});
}

EMBER_TEST(Lighting, ModelSpaceGivesTheWorldSpaceResult)
{
    // A turned, scaled, moved draw: the lights moved into its model space light a model-space
    // vertex as the world-space formula lights the same vertex in the world.
    Lights lights = dark();
    lights.sky = { 0.4f, 0.4f, 0.5f };
    lights.ground = { 0.1f, 0.1f, 0.1f };
    lights.direction = normalize(Vec3{ 1.0f, -2.0f, -0.5f });
    lights.directional = { 0.6f, 0.6f, 0.5f };
    lights.points.push_back({ { 1.0f, 2.0f, 3.0f }, 6.0f, { 0.9f, 0.3f, 0.1f } });

    const Mat4 transform =
        scaling({ 2.0f, 2.0f, 2.0f }) * rotation_y(0.7f) * rotation_x(-0.4f) * translation({ 0.5f, -0.25f, 1.0f });
    const Vec3 position = { 0.3f, 0.6f, -0.2f };
    const Vec3 normal = normalize(Vec3{ 0.2f, 0.9f, 0.4f });

    const ModelLights model = to_model_space(lights, transform);
    const ModelLights world = to_model_space(lights, Mat4::identity());
    const Vec3 world_position = transform_point(position, transform);
    const Vec3 world_normal = normalize(transform_direction(normal, transform));

    check_near(ember_ctx, light_vertex(model, position, normal), light_vertex(world, world_position, world_normal));
}

EMBER_TEST(Lighting, ShadeIsTheGsScale)
{
    const Color white = Color::opaque(255, 255, 255);

    // Lit 1.0, white: 128 (1.0 for MODULATE), alpha opaque 128.
    GsColor c = shade({ 1.0f, 1.0f, 1.0f }, white, white);
    EMBER_CHECK_EQ(c.r, 128u);
    EMBER_CHECK_EQ(c.b, 128u);
    EMBER_CHECK_EQ(c.a, 128u);

    // Overbright to 255, then clamped; the vertex's and the material's colours multiply in, and
    // the result rounds to the nearest (lighting.hpp).
    c = shade({ 2.0f, 0.5f, 3.0f }, Color::opaque(255, 255, 128), Color::opaque(255, 128, 255));
    EMBER_CHECK_EQ(c.r, 255u); // 2 * 128 = 256, clamped
    EMBER_CHECK_EQ(c.g, 32u);  // 0.5 * 128 * 128 / 255 = 32.1
    EMBER_CHECK_EQ(c.b, 193u); // 3 * 128 * 128 / 255 = 192.8
}
