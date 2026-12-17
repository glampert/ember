// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: lighting.cpp
// Brief: The lights in a draw's model space, and the CPU reference of the per-vertex lighting.
// ================================================================================================

#include "ember/engine/renderer/lighting.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/math/matrix.hpp"
#include "ember/engine/math/scalar.hpp"
#include "ember/engine/math/vector.hpp"

namespace ember::renderer
{

namespace
{

Vec3 row_xyz(const Vec4& row)
{
    return { row.x, row.y, row.z };
}

// A unit vector, or `fallback` for one too short to normalize.
Vec3 unit(const Vec3& v, const Vec3& fallback)
{
    const f32 length_sq = length_squared(v);
    return length_sq > 1e-12f ? v * math::rsqrt(length_sq) : fallback;
}

u8 to_gs(f32 value)
{
    const f32 clamped = math::clamp(value, 0.0f, 255.0f);
    return static_cast<u8>(clamped + 0.5f); // to the nearest, as VU1's ftoi0 of value + 0.5
}

} // namespace

ModelLights to_model_space(const Lights& lights, const Mat4& transform)
{
    // The scale is uniform: every row of the upper 3x3 is as long.
    const f32 scale = length(row_xyz(transform.rows[0]));
    EMBER_ASSERT_MSG(math::abs(length(row_xyz(transform.rows[1])) - scale) <= scale * 1e-3f &&
                         math::abs(length(row_xyz(transform.rows[2])) - scale) <= scale * 1e-3f,
                     "a static mesh's transform must scale uniformly (lighting.hpp)");

    const Mat4 to_model = inverse_affine(transform);

    ModelLights out = {};
    out.up = unit(transform_direction({ 0.0f, 1.0f, 0.0f }, to_model), { 0.0f, 1.0f, 0.0f });
    out.ground = lights.ground;
    out.sky_delta = lights.sky - lights.ground;
    out.to_light = unit(transform_direction(-lights.direction, to_model), { 0.0f, 1.0f, 0.0f });
    out.directional = lights.directional;

    for (u32 i = 0; i < lights.points.size(); ++i)
    {
        const PointLight& light = lights.points[i];
        ModelPointLight& model = out.points[i];
        if (light.radius <= 0.0f || scale <= 0.0f)
        {
            continue; // stays dark
        }

        const f32 radius = light.radius / scale;
        model.position = transform_point(light.position, to_model);
        model.inv_radius_sq = 1.0f / (radius * radius);
        model.color = light.color;
    }
    return out;
}

Vec3 light_vertex(const ModelLights& lights, const Vec3& position, const Vec3& normal)
{
    const f32 up = dot(normal, lights.up) * 0.5f + 0.5f;
    Vec3 lit = lights.ground + lights.sky_delta * up;
    lit = lit + lights.directional * math::max(dot(normal, lights.to_light), 0.0f);

    for (const ModelPointLight& light : lights.points)
    {
        const Vec3 d = light.position - position;
        const f32 distance_sq = length_squared(d);
        if (distance_sq <= 0.0f)
        {
            continue; // at the light: VU1's rsqrt saturates there, a case the scenes avoid
        }
        const f32 falloff = math::max(1.0f - distance_sq * light.inv_radius_sq, 0.0f);
        const f32 facing = math::max(dot(normal, d), 0.0f) * math::rsqrt(distance_sq);
        lit = lit + light.color * (facing * falloff);
    }
    return lit;
}

Vec4 material_scale(Color material)
{
    constexpr f32 kRgb = 128.0f / (255.0f * 255.0f);
    const f32 opaque = static_cast<f32>(kColorAlphaOpaque);
    return { static_cast<f32>(material.r) * kRgb, static_cast<f32>(material.g) * kRgb,
             static_cast<f32>(material.b) * kRgb, static_cast<f32>(material.a) * 128.0f / (opaque * opaque) };
}

GsColor shade(const Vec3& lit, Color vertex, Color material)
{
    const Vec4 scale = material_scale(material);
    GsColor out;
    out.r = to_gs(lit.x * static_cast<f32>(vertex.r) * scale.x);
    out.g = to_gs(lit.y * static_cast<f32>(vertex.g) * scale.y);
    out.b = to_gs(lit.z * static_cast<f32>(vertex.b) * scale.z);
    out.a = to_gs(static_cast<f32>(vertex.a) * scale.w);
    return out;
}

} // namespace ember::renderer
