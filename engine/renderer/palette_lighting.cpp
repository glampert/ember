// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: palette_lighting.cpp
// Brief: light_relief_palette: a surface's palette normals lit into relief and highlight.
//
// Everything is moved into the surface's tangent space once (the lights' directions, the up vector,
// the half vectors), so each palette normal costs a few dot products and the highlight's power is
// repeated squaring: no pow, which is a libm call on the EE.
// ================================================================================================

#include "ember/engine/renderer/palette_lighting.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/math/scalar.hpp"
#include "ember/engine/math/vector.hpp"

namespace ember::renderer
{

namespace
{

// The directional light and the point lights.
constexpr u32 kMaxLights = 1 + kMaxPointLights;

struct TangentLight
{
    Vec3 to_light; // unit, tangent space
    Vec3 half;     // unit, between to_light and the eye
    Vec3 color;    // after falloff
    f32 luminance; // of color
};

f32 luminance(const Vec3& color)
{
    return color.x * 0.299f + color.y * 0.587f + color.z * 0.114f;
}

Vec3 to_tangent(const TangentFrame& frame, const Vec3& v)
{
    return { dot(v, frame.tangent), dot(v, frame.bitangent), dot(v, frame.normal) };
}

// A unit vector, or `fallback` for one too short to normalize (the EE has no NaN to warn of it).
Vec3 unit(const Vec3& v, const Vec3& fallback)
{
    const f32 length_sq = length_squared(v);
    return length_sq > 1e-12f ? v * math::rsqrt(length_sq) : fallback;
}

u8 to_byte(f32 value)
{
    return static_cast<u8>(math::clamp(value, 0.0f, 255.0f) + 0.5f);
}

// x to the power `squarings` doublings: 2^squarings.
f32 power(f32 x, u32 squarings)
{
    for (u32 i = 0; i < squarings; ++i)
    {
        x *= x;
    }
    return x;
}

} // namespace

void light_relief_palette(const ModelLights& lights, const TangentFrame& frame, const Vec3& centre, const Vec3& eye,
                          std::span<const Vec3> normals, const ReliefLighting& params,
                          std::span<PaletteColor, kPaletteColors> out)
{
    EMBER_ASSERT(normals.size() <= kPaletteColors);
    EMBER_ASSERT_MSG(params.specular_power >= 1 && params.specular_power <= 256 &&
                         (params.specular_power & (params.specular_power - 1)) == 0,
                     "the highlight's power must be a power of two");

    u32 squarings = 0;
    for (u32 p = params.specular_power; p > 1; p >>= 1)
    {
        ++squarings;
    }

    const Vec3 to_eye = to_tangent(frame, unit(eye - centre, frame.normal));

    // The hemisphere ambient by luminance is linear in the normal: a0 + a1 * dot(n, up).
    const Vec3 up = to_tangent(frame, lights.up);
    const f32 a0 = luminance(lights.ground + lights.sky_delta * 0.5f);
    const f32 a1 = luminance(lights.sky_delta) * 0.5f;

    TangentLight active[kMaxLights];
    u32 count = 0;

    if (luminance(lights.directional) > 0.0f)
    {
        TangentLight& light = active[count++];
        light.to_light = to_tangent(frame, lights.to_light);
        light.color = lights.directional;
    }

    for (const ModelPointLight& point : lights.points)
    {
        const Vec3 d = point.position - centre;
        const f32 falloff = math::max(1.0f - length_squared(d) * point.inv_radius_sq, 0.0f);
        const Vec3 color = point.color * falloff;
        if (luminance(color) <= 0.0f)
        {
            continue;
        }

        TangentLight& light = active[count++];
        light.to_light = to_tangent(frame, unit(d, frame.normal));
        light.color = color;
    }

    for (u32 i = 0; i < count; ++i)
    {
        active[i].half = unit(active[i].to_light + to_eye, active[i].to_light);
        active[i].luminance = luminance(active[i].color);
    }

    // The light the surface's own normal, (0, 0, 1) in tangent space, gets.
    f32 flat = a0 + a1 * up.z;
    for (u32 i = 0; i < count; ++i)
    {
        flat += active[i].luminance * math::max(active[i].to_light.z, 0.0f);
    }
    const f32 relief_scale = flat > 1e-4f ? 128.0f / flat : 0.0f;

    for (u32 entry = 0; entry < kPaletteColors; ++entry)
    {
        if (entry >= normals.size() || relief_scale == 0.0f)
        {
            out[entry] = { 0, 0, 0, 0x80 };
            continue;
        }

        const Vec3& n = normals[entry];
        f32 light = a0 + a1 * dot(n, up);
        Vec3 highlight = {};
        for (u32 i = 0; i < count; ++i)
        {
            const f32 facing = math::max(dot(n, active[i].to_light), 0.0f);
            light += active[i].luminance * facing;

            const f32 h = math::max(dot(n, active[i].half), 0.0f);
            highlight = highlight + active[i].color * (power(h, squarings) * facing);
        }

        highlight = highlight * (params.specular * 255.0f);
        out[entry] = { to_byte(highlight.x), to_byte(highlight.y), to_byte(highlight.z),
                       to_byte(light * relief_scale) };
    }
}

void scale_relief(std::span<const Vec3> normals, f32 scale, std::span<Vec3> out)
{
    EMBER_ASSERT(out.size() >= normals.size());
    for (usize i = 0; i < normals.size(); ++i)
    {
        const Vec3& n = normals[i];
        out[i] = normalize(Vec3{ n.x * scale, n.y * scale, n.z });
    }
}

} // namespace ember::renderer
