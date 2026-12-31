// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: static_lit.hpp
// Brief: The EE's side of StaticLit (vu1progs/static_lit.vusl): a static mesh's batches, the
//        draw header sent in front of each, and the passes' GS state. Host-safe: the batches and
//        the header are built and tested on both platforms; programs.cpp checks the layouts
//        against the header oxide-vusl generates.
//
//   const u32 qwords = vu::static_lit_mesh_qwords(desc.indices.size()); // the buffer
//   vu::build_static_lit_batches(desc, buffer, batches);                // once, at creation
//   vu::StaticLitDraw draw;
//   vu::set_static_lit_draw(draw, model_view_projection, model_lights, material_scale(color));
//   vu::set_static_lit_pass(draw, 0, registers);                        // each pass
//   ...then per batch: the draw unpacked at TOPS, the batch REF'd behind it, MSCAL.
// ================================================================================================
#pragma once

#include "ember/engine/math/types.hpp"
#include "ember/engine/renderer/lighting.hpp"
#include "ember/engine/renderer/types.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::gfx::vu
{

constexpr u32 kStaticLitPasses = 3;        // a material's passes, kMaxMaterialPasses
constexpr u32 kStaticLitPassRegisters = 9; // TEX0, TEX1, MIPTBP1, MIPTBP2, CLAMP, ALPHA, TEST, ZBUF, PRIM
constexpr u32 kStaticLitPassPrim = 8;      // PRIM's place in a pass's registers
constexpr u32 kStaticLitPointLights = 4;   // kMaxPointLights
constexpr u32 kStaticLitDrawQwords = 49;   // the draw header, at the half's start
constexpr u32 kStaticLitVertexQwords = 4;  // position, normal, colour, ST
constexpr u32 kStaticLitCountQwords = 1;   // the batch's count, before its vertices

// A batch's count and vertices are one UNPACK (at most 256 qwords) behind the header: 63
// vertices, 21 triangles. The half holds the header and that (programs.cpp checks it against
// the program's own limit).
constexpr u32 kStaticLitBatchVertices = 63;

static_assert(kStaticLitCountQwords + kStaticLitBatchVertices * kStaticLitVertexQwords <= 256 &&
                  kStaticLitBatchVertices % 3 == 0,
              "a batch is one UNPACK of whole triangles");

static_assert(kStaticLitPasses == renderer::kMaxMaterialPasses && kStaticLitPointLights == renderer::kMaxPointLights,
              "StaticLit's header holds a material's passes and the point lights");

// A pass's GS state: an A+D packet, its tag (NLOOP 9, EOP) and nine register writes.
struct alignas(16) StaticLitPass
{
    Qword tag;
    Qword regs[kStaticLitPassRegisters];
};

struct alignas(16) StaticLitPointLight
{
    Vec4 position; // xyz in model space; w: 1 / r²
    Vec4 color;
};

// static_lit.vusl's Draw, qword for qword.
struct alignas(16) StaticLitDraw
{
    Mat4 model_view_projection; // the rows, with the guard band's screen scale (vu::set_view_projection)
    Vec4 up;
    Vec4 ground;
    Vec4 sky_delta;
    Vec4 to_light;
    Vec4 directional;
    StaticLitPointLight points[kStaticLitPointLights];
    Vec4 material;
    u32 pad[3];
    s32 pass_count; // the w lane: an int16 to the program
    StaticLitPass passes[kStaticLitPasses];
};
static_assert(sizeof(StaticLitDraw) == kStaticLitDrawQwords * 16, "static_lit.vusl's Draw");

// static_lit.vusl's Vertex.
struct alignas(16) StaticLitVertex
{
    Vec4 position;
    Vec4 normal;
    Vec4 color; // 0 to 255, native
    Vec4 st;
};
static_assert(sizeof(StaticLitVertex) == kStaticLitVertexQwords * 16, "static_lit.vusl's Vertex");

// A batch in a mesh's buffer: its count qword and vertices, REF'd as one UNPACK. Trivial, so a
// mesh's table is a plain buffer (mem::make_unique<StaticLitBatch[]>).
struct StaticLitBatch
{
    u32 first_qword;
    u32 qwords;
};

// What a mesh of `index_count` indices takes: its batches, and its buffer's qwords.
constexpr u32 static_lit_batch_count(u32 index_count)
{
    return (index_count + kStaticLitBatchVertices - 1) / kStaticLitBatchVertices;
}

constexpr u32 static_lit_mesh_qwords(u32 index_count)
{
    return static_lit_batch_count(index_count) * kStaticLitCountQwords + index_count * kStaticLitVertexQwords;
}

// The mesh's triangles expanded into batches of whole triangles, each its count (w lane) and its
// vertices, into `buffer` (static_lit_mesh_qwords) and `batches` (static_lit_batch_count).
void build_static_lit_batches(const renderer::StaticMeshDesc& desc, std::span<Qword> buffer,
                              std::span<StaticLitBatch> batches);

// The draw's transform and lights. `material` is renderer::material_scale of the material's colour.
void set_static_lit_draw(StaticLitDraw& draw, const Mat4& model_view_projection, const renderer::ModelLights& lights,
                         const Vec4& material);

// A pass's registers, in the order the A+D block writes them.
struct StaticLitPassRegisters
{
    u64 tex0 = 0;
    u64 tex1 = 0;
    u64 miptbp1 = 0; // a mipmapped texture's levels 1-3 (else unused: TEX1's MXL is 0)
    u64 miptbp2 = 0; // levels 4-6
    u64 clamp = 0;
    u64 alpha = 0;
    u64 test = 0;
    u64 zbuf = 0;
    u64 prim = 0;
};

// Pass `pass` of the draw (from 0, in order), counted in pass_count.
void set_static_lit_pass(StaticLitDraw& draw, u32 pass, const StaticLitPassRegisters& registers);

// A pass's ALPHA and PRIM for its blend (and whether it is textured).
u64 static_lit_alpha(renderer::PassBlend blend, u8 fix);
u64 static_lit_prim(bool textured, renderer::PassBlend blend);

} // namespace ember::gfx::vu
