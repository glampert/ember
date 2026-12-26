// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: displace.cpp
// Brief: Displace's head, its patches' judgement and the passes' PRIM (displace.hpp).
// ================================================================================================

#include "ember/engine/ps2/gfx/vu/displace.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/math/matrix.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"

namespace ember::gfx::vu
{
namespace
{

Vec4 vec4(const Vec3& v, f32 w)
{
    return { v.x, v.y, v.z, w };
}

// A patch's first point (before displacement) and its first point's ST.
Vec3 patch_origin(const renderer::DisplacedShape& shape, u32 px, u32 py)
{
    const f32 i = static_cast<f32>(px * shape.quads);
    const f32 j = static_cast<f32>(py * shape.quads);
    return shape.origin + shape.step_u * i + shape.step_v * j;
}

} // namespace

void set_displace_shape(DisplaceShape& out, const renderer::DisplacedShape& shape)
{
    out.displace = vec4(shape.displace, 0.0f);
    out.slope_u = vec4(shape.slope_u, 0.0f);
    out.slope_v = vec4(shape.slope_v, 0.0f);
    out.normal = vec4(shape.normal, 0.0f);
    out.step_u = vec4(shape.step_u, 0.0f);
    out.step_v = vec4(shape.step_v, 0.0f);
    out.st_step_u = { shape.st_step, 0.0f, 0.0f, 0.0f };
    out.st_step_v = { 0.0f, shape.st_step, 0.0f, 0.0f };
}

void set_displace_patch(DisplacePatch& out, const renderer::DisplacedShape& shape, u32 px, u32 py, bool list)
{
    EMBER_ASSERT(px < renderer::kDisplacementPatches && py < renderer::kDisplacementPatches);

    const Vec3 origin = patch_origin(shape, px, py);
    const u32 side = shape.quads + 1;
    out.origin[0] = origin.x;
    out.origin[1] = origin.y;
    out.origin[2] = origin.z;
    out.list = list ? 1 : 0;
    out.st[0] = static_cast<f32>(px * shape.quads) * shape.st_step;
    out.st[1] = static_cast<f32>(py * shape.quads) * shape.st_step;
    out.side = static_cast<s32>(side);
    out.count = static_cast<s32>(side * side);
}

PatchSend classify_patch(const Mat4& model_view_projection, const f32 (&clip_scale)[3],
                         const renderer::DisplacedShape& shape, u32 px, u32 py)
{
    const Vec3 origin = patch_origin(shape, px, py);
    const f32 quads = static_cast<f32>(shape.quads);
    const Vec3 across = shape.step_u * quads;
    const Vec3 down = shape.step_v * quads;

    // Each corner's distance inside each plane of the program's judgement, |c * scale| <= w: x, y
    // and z on both sides. A plane every corner is outside culls the patch; inside all of them, the
    // points (inside the corners' hull) are inside too.
    constexpr u32 kPlanes = 6;
    bool all_outside[kPlanes] = { true, true, true, true, true, true };
    bool inside = true;
    for (u32 corner = 0; corner < 8; ++corner)
    {
        Vec3 p = origin;
        p = (corner & 1u) != 0 ? p + across : p;
        p = (corner & 2u) != 0 ? p + down : p;
        p = (corner & 4u) != 0 ? p + shape.displace : p;

        const Vec4 clip = project(p, model_view_projection);
        const f32 coordinates[3] = { clip.x * clip_scale[0], clip.y * clip_scale[1], clip.z * clip_scale[2] };
        for (u32 axis = 0; axis < 3; ++axis)
        {
            const bool above = coordinates[axis] > clip.w;
            const bool below = coordinates[axis] < -clip.w;
            all_outside[axis * 2] = all_outside[axis * 2] && above;
            all_outside[axis * 2 + 1] = all_outside[axis * 2 + 1] && below;

            // A margin of a thousandth keeps a corner the EE and VU1 round apart on one side.
            const f32 reach = clip.w * 0.999f;
            inside = inside && coordinates[axis] <= reach && coordinates[axis] >= -reach;
        }
    }

    for (const bool outside : all_outside)
    {
        if (outside)
        {
            return PatchSend::Culled;
        }
    }
    return inside ? PatchSend::Strips : PatchSend::Triangles;
}

u64 displace_prim(bool textured, renderer::PassBlend blend, PatchSend send, bool wire)
{
    const gs::PrimType type = wire ? gs::PrimType::LineStrip
                                   : (send == PatchSend::Strips ? gs::PrimType::TriangleStrip : gs::PrimType::Triangle);
    return gs::prim({ .type = type,
                      .shading = gs::Shading::Gouraud,
                      .textured = textured,
                      .blend = blend != renderer::PassBlend::Opaque,
                      .coords = gs::TexCoords::Stq });
}

} // namespace ember::gfx::vu
