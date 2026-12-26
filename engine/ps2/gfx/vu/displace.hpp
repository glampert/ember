// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: displace.hpp
// Brief: The EE's side of Displace (vu1progs/displace.vusl, R6, D-66): a displaced surface's
//        patches, the head sent in front of each (StaticLit's draw header, the surface's shape and
//        the patch's two qwords), how each patch is sent (culled, strips or triangles), and the
//        passes' PRIM. Host-safe: built and tested on both platforms; programs.cpp checks the
//        layouts against the header oxide-vusl generates.
//
//   vu::DisplaceHead head;
//   vu::set_static_lit_draw(head.draw, model_view_projection, model_lights, material);
//   vu::set_static_lit_pass(head.draw, 0, registers);          // prim: vu::displace_prim(...)
//   vu::set_displace_shape(head.shape, renderer::displaced_shape(desc, height, quads));
//   for each patch: vu::classify_patch(...); vu::set_displace_patch(head.patch, shape, px, py, list);
//   ...then the head unpacked at TOPS, the patch's points REF'd (V4_16) behind it, MSCAL.
// ================================================================================================
#pragma once

#include "ember/engine/math/types.hpp"
#include "ember/engine/ps2/gfx/vu/layout.hpp"
#include "ember/engine/ps2/gfx/vu/static_lit.hpp"
#include "ember/engine/renderer/displacement.hpp"
#include "ember/engine/renderer/types.hpp"
#include "ember/engine/types.hpp"

namespace ember::gfx::vu
{

constexpr u32 kDisplaceShapeQwords = 8;
constexpr u32 kDisplacePatchQwords = 2;
constexpr u32 kDisplaceHeadQwords = kStaticLitDrawQwords + kDisplaceShapeQwords + kDisplacePatchQwords;
constexpr u32 kDisplaceProjectedQwords = 4; // a point projected in the program's two rows

// displace.vusl's Shape: the surface in the draw's model space (renderer::DisplacedShape).
struct alignas(16) DisplaceShape
{
    Vec4 displace;
    Vec4 slope_u;
    Vec4 slope_v;
    Vec4 normal;
    Vec4 step_u;
    Vec4 step_v;
    Vec4 st_step_u;
    Vec4 st_step_v;
};
static_assert(sizeof(DisplaceShape) == kDisplaceShapeQwords * 16, "displace.vusl's Shape");

// displace.vusl's patch qwords (the members of its Batch between the shape and the points).
struct alignas(16) DisplacePatch
{
    f32 origin[3];
    s32 list; // an int16 to the program: 0 strips, 1 triangles
    f32 st[2];
    s32 side;  // points along each side
    s32 count; // side x side
};
static_assert(sizeof(DisplacePatch) == kDisplacePatchQwords * 16, "displace.vusl's patch qwords");

// What a patch's batch starts with, qword for qword.
struct alignas(16) DisplaceHead
{
    StaticLitDraw draw;
    DisplaceShape shape;
    DisplacePatch patch;
};
static_assert(sizeof(DisplaceHead) == kDisplaceHeadQwords * 16, "displace.vusl's Batch head");

// A patch's batch by its last write: the head, the points (a qword each once unpacked), the two
// rows the program projects into.
constexpr u32 displace_batch_qwords(u32 quads)
{
    return kDisplaceHeadQwords + renderer::displacement_patch_points(quads) +
           2 * (quads + 1) * kDisplaceProjectedQwords;
}

static_assert(displace_batch_qwords(renderer::kDisplacementMaxQuads) <= kInputHalfQwords,
              "the finest patch fits a double-buffer half, its last write included");
static_assert(renderer::displacement_patch_points(renderer::kDisplacementMaxQuads) <= 256,
              "a patch's points are one UNPACK");

// The shape's qwords from the draw's shape.
void set_displace_shape(DisplaceShape& out, const renderer::DisplacedShape& shape);

// The patch at column `px` and row `py` (0 to kDisplacementPatches - 1) of the shape's surface.
void set_displace_patch(DisplacePatch& out, const renderer::DisplacedShape& shape, u32 px, u32 py, bool list);

// How a patch is sent, judged on its bounds (its quad, and the quad moved out to height 1) in clip
// space with the frame's guard band judgement (FrameConstants::clip_scale), as the program judges
// its points: wholly outside one plane, culled; wholly inside the band, strips; else triangles
// that the program judges and clips one by one.
enum class PatchSend : u8
{
    Culled,
    Strips,
    Triangles,
};

PatchSend classify_patch(const Mat4& model_view_projection, const f32 (&clip_scale)[3],
                         const renderer::DisplacedShape& shape, u32 px, u32 py);

// A pass's PRIM: TRISTRIP for strips, TRIANGLE for a patch sent as triangles (the clipper's fans),
// LINESTRIP in wire mode.
u64 displace_prim(bool textured, renderer::PassBlend blend, PatchSend send, bool wire);

} // namespace ember::gfx::vu
