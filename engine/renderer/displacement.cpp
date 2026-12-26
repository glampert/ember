// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: displacement.cpp
// Brief: A displaced surface's shape and its points' reference formula (displacement.hpp).
// ================================================================================================

#include "ember/engine/renderer/displacement.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/math/vector.hpp"

namespace ember::renderer
{

DisplacedShape displaced_shape(const DisplacedSurfaceDesc& surface, f32 height, u32 quads)
{
    EMBER_ASSERT(surface.image != nullptr && displacement_level(quads) < kDisplacementLevels);

    const TangentFrame& frame = surface.frame;
    const f32 extent = surface.half_extent;
    const u32 n = kDisplacementPatches * quads;
    const f32 step = 2.0f * extent / static_cast<f32>(n);
    const f32 slope = height / (2.0f * extent) * surface.image->gradient_scale;

    DisplacedShape shape;
    shape.origin = surface.centre - frame.tangent * extent + frame.bitangent * extent;
    shape.step_u = frame.tangent * step;
    shape.step_v = frame.bitangent * -step;
    shape.displace = frame.normal * height;
    shape.slope_u = frame.tangent * -slope;
    shape.slope_v = frame.bitangent * slope;
    shape.normal = frame.normal;
    shape.st_step = 1.0f / static_cast<f32>(n);
    shape.quads = quads;
    shape.points = n + 1;
    return shape;
}

const DisplacementPoint& displacement_point_at(const DisplacementImage& image, u32 quads, u32 i, u32 j)
{
    const u32 level = displacement_level(quads);
    const u32 n = kDisplacementPatches * quads;
    EMBER_ASSERT(level < kDisplacementLevels && i <= n && j <= n);

    const u32 px = i / quads < kDisplacementPatches ? i / quads : kDisplacementPatches - 1;
    const u32 py = j / quads < kDisplacementPatches ? j / quads : kDisplacementPatches - 1;
    const u32 patch = py * kDisplacementPatches + px;
    const u32 in_patch = (j - py * quads) * (quads + 1) + (i - px * quads);
    return image.levels[level][patch * displacement_patch_stride(quads) + in_patch];
}

DisplacedVertex displace_point(const DisplacedShape& shape, const DisplacementImage& image, u32 i, u32 j)
{
    const DisplacementPoint& point = displacement_point_at(image, shape.quads, i, j);
    const f32 h = static_cast<f32>(point.height) * kDisplacementLaneScale;
    const f32 gu = static_cast<f32>(point.gradient_u) * kDisplacementLaneScale;
    const f32 gv = static_cast<f32>(point.gradient_v) * kDisplacementLaneScale;
    const f32 fi = static_cast<f32>(i);
    const f32 fj = static_cast<f32>(j);

    DisplacedVertex out;
    out.position = shape.origin + shape.step_u * fi + shape.step_v * fj + shape.displace * h;
    out.normal = normalize(shape.normal + shape.slope_u * gu + shape.slope_v * gv);
    out.st = { fi * shape.st_step, fj * shape.st_step };
    return out;
}

Vec4 displaced_material_scale(Color material)
{
    const Vec4 scale = material_scale(material);
    const f32 opaque = static_cast<f32>(kColorAlphaOpaque);
    return { scale.x * 255.0f, scale.y * 255.0f, scale.z * 255.0f, scale.w * opaque };
}

f32 relief_scale(const DisplacementImage& image, f32 height, f32 half_extent)
{
    EMBER_ASSERT(image.depth > 0.0f && half_extent > 0.0f);
    return height / (2.0f * half_extent * image.depth);
}

} // namespace ember::renderer
