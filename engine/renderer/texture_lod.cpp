// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: texture_lod.cpp
// Brief: Mip level selection: K per draw, as texture_lod.hpp describes.
// ================================================================================================

#include "ember/engine/renderer/texture_lod.hpp"

#include "ember/engine/math/scalar.hpp"
#include "ember/engine/math/vector.hpp"

namespace ember::renderer
{

namespace
{

// 1 / ln 2, as bits: the EE compiler would round a literal toward zero.
constexpr f32 kInvLn2 = math::float_from_bits(0x3FB8AA3Bu); // 1.44269504

f32 triangle_area(const Vec3& a, const Vec3& b, const Vec3& c)
{
    return 0.5f * length(cross(b - a, c - a));
}

f32 uv_triangle_area(const Vec2& a, const Vec2& b, const Vec2& c)
{
    const f32 area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
    return 0.5f * math::abs(area);
}

} // namespace

f32 lod_log2(f32 x)
{
    return x > 0.0f ? math::log(x) * kInvLn2 : 0.0f;
}

s32 lod_to_k(f32 lod)
{
    const f32 sixteenths = math::round(lod * 16.0f);
    if (sixteenths <= static_cast<f32>(kLodKMin))
    {
        return kLodKMin;
    }
    if (sixteenths >= static_cast<f32>(kLodKMax))
    {
        return kLodKMax;
    }
    return static_cast<s32>(sixteenths);
}

f32 uv_density(std::span<const StaticMeshVertex> vertices, std::span<const u16> indices)
{
    f32 model_area = 0.0f;
    f32 uv_area = 0.0f;
    for (usize i = 0; i + 2 < indices.size(); i += 3)
    {
        const StaticMeshVertex& a = vertices[indices[i]];
        const StaticMeshVertex& b = vertices[indices[i + 1]];
        const StaticMeshVertex& c = vertices[indices[i + 2]];
        model_area += triangle_area(a.position, b.position, c.position);
        uv_area += uv_triangle_area(a.uv, b.uv, c.uv);
    }
    if (!(model_area > 0.0f) || !(uv_area > 0.0f))
    {
        return 0.0f;
    }
    return math::sqrt(uv_area / model_area);
}

f32 smallest_scale(const Mat4& transform)
{
    f32 smallest = math::kFloatMax;
    for (u32 axis = 0; axis < 3; ++axis)
    {
        const Vec4& row = transform.rows[axis];
        smallest = math::min(smallest, length(Vec3{ row.x, row.y, row.z }));
    }
    return smallest;
}

f32 texel_density_log2(u32 width, u32 height, f32 uv_density, const Mat4& transform)
{
    const f32 scale = smallest_scale(transform);
    if (!(scale > 0.0f) || !(uv_density > 0.0f))
    {
        return 0.0f;
    }
    const f32 texels = math::sqrt(static_cast<f32>(width) * static_cast<f32>(height));
    return lod_log2(texels * uv_density / scale);
}

s32 mesh_lod_k(f32 texel_density_log2, f32 pixels_per_unit)
{
    return lod_to_k(texel_density_log2 - lod_log2(pixels_per_unit));
}

s32 sprite_lod_k(const Rect& uv, f32 pixel_width, f32 pixel_height)
{
    const f32 across = pixel_width > 0.0f ? math::abs(uv.width) / pixel_width : 0.0f;
    const f32 down = pixel_height > 0.0f ? math::abs(uv.height) / pixel_height : 0.0f;
    return lod_to_k(lod_log2(math::max(across, down)));
}

} // namespace ember::renderer
