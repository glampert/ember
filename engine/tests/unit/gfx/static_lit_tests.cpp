// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: static_lit_tests.cpp
// Brief: StaticLit's EE side (ps2/gfx/vu/static_lit.hpp), host-safe: a mesh's batches, the draw
//        header, the pass blocks' registers against hand-assembled values.
// ================================================================================================

#include "ember/engine/ps2/gfx/gs/gif.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"
#include "ember/engine/ps2/gfx/vu/static_lit.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;
using namespace ember::gfx;

namespace
{

constexpr u32 kTriangles = 30; // 90 vertices: a full batch of 63 and one of 27

alignas(16) static Qword s_buffer[vu::static_lit_mesh_qwords(kTriangles * 3)];

} // namespace

EMBER_TEST(StaticLitBatches, SplitIntoWholeTrianglesAtTheLimit)
{
    // Four distinct vertices; the triangles walk them so every vertex of the list is known.
    renderer::StaticMeshVertex vertices[4];
    for (u32 i = 0; i < 4; ++i)
    {
        const f32 f = static_cast<f32>(i);
        vertices[i].position = { f, f + 0.5f, -f };
        vertices[i].normal = { 0.0f, 1.0f, 0.0f };
        vertices[i].uv = { f * 0.25f, 1.0f - f * 0.25f };
        vertices[i].color = Color::opaque(static_cast<u8>(10 * i), static_cast<u8>(20 * i), static_cast<u8>(30 * i));
    }
    u16 indices[kTriangles * 3];
    for (u32 i = 0; i < kTriangles * 3; ++i)
    {
        indices[i] = static_cast<u16>(i % 4);
    }

    EMBER_CHECK_EQ(vu::static_lit_batch_count(kTriangles * 3), 2u);
    EMBER_CHECK_EQ(vu::static_lit_mesh_qwords(kTriangles * 3), 2u + 90u * 4u);

    vu::StaticLitBatch batches[2];
    vu::build_static_lit_batches({ vertices, indices }, s_buffer, batches);

    EMBER_CHECK_EQ(batches[0].first_qword, 0u);
    EMBER_CHECK_EQ(batches[0].qwords, 1u + 63u * 4u);
    EMBER_CHECK_EQ(batches[1].first_qword, 1u + 63u * 4u);
    EMBER_CHECK_EQ(batches[1].qwords, 1u + 27u * 4u);
    EMBER_CHECK_EQ(s_buffer[batches[0].first_qword].sw[3], 63u);
    EMBER_CHECK_EQ(s_buffer[batches[1].first_qword].sw[3], 27u);

    // The second batch's first vertex is list vertex 63: vertex 63 % 4 = 3.
    vu::StaticLitVertex v;
    std::memcpy(static_cast<void*>(&v), &s_buffer[batches[1].first_qword + 1], sizeof(v));
    EMBER_CHECK_EQ(v.position.x, 3.0f);
    EMBER_CHECK_EQ(v.position.y, 3.5f);
    EMBER_CHECK_EQ(v.position.z, -3.0f);
    EMBER_CHECK_EQ(v.position.w, 1.0f);
    EMBER_CHECK_EQ(v.normal.y, 1.0f);
    EMBER_CHECK_EQ(v.color.x, 30.0f);
    EMBER_CHECK_EQ(v.color.z, 90.0f);
    EMBER_CHECK_EQ(v.st.x, 0.75f);
    EMBER_CHECK_EQ(v.st.y, 0.25f);

    // The last vertex written is list vertex 89 (89 % 4 = 1), at the buffer's end.
    std::memcpy(static_cast<void*>(&v), &s_buffer[vu::static_lit_mesh_qwords(kTriangles * 3) - 4], sizeof(v));
    EMBER_CHECK_EQ(v.position.x, 1.0f);
}

EMBER_TEST(StaticLitBatches, DrawHeaderAndPassBlocks)
{
    renderer::ModelLights lights;
    lights.up = { 0.0f, 1.0f, 0.0f };
    lights.ground = { 0.1f, 0.2f, 0.3f };
    lights.points[2] = { { 1.0f, 2.0f, 3.0f }, 0.25f, { 0.5f, 0.6f, 0.7f } };

    vu::StaticLitDraw draw;
    Mat4 mvp = Mat4::identity();
    mvp.rows[3] = { 4.0f, 5.0f, 6.0f, 1.0f };
    vu::set_static_lit_draw(draw, mvp, lights, { 1.0f, 2.0f, 3.0f, 4.0f });
    EMBER_CHECK_EQ(draw.model_view_projection.rows[3].y, 5.0f);
    EMBER_CHECK_EQ(draw.ground.z, 0.3f);
    EMBER_CHECK_EQ(draw.points[2].position.z, 3.0f);
    EMBER_CHECK_EQ(draw.points[2].position.w, 0.25f); // 1 / r²
    EMBER_CHECK_EQ(draw.points[2].color.y, 0.6f);
    EMBER_CHECK_EQ(draw.material.w, 4.0f);
    EMBER_CHECK_EQ(draw.pass_count, 0);

    vu::StaticLitPassRegisters registers;
    registers.tex0 = 0x1111;
    registers.tex1 = 0x2222;
    registers.miptbp1 = 0x3333;
    registers.miptbp2 = 0x4444;
    registers.clamp = 0x5555;
    registers.alpha = 0x6666;
    registers.test = 0x7777;
    registers.zbuf = 0x8888;
    registers.prim = 0x9999;
    vu::set_static_lit_pass(draw, 0, registers);
    vu::set_static_lit_pass(draw, 1, registers);
    EMBER_CHECK_EQ(draw.pass_count, 2);

    // An A+D packet: NLOOP 9 with EOP, then the registers in order, each its address in the high half.
    const vu::StaticLitPass& pass = draw.passes[1];
    const gs::GifTag tag = gs::ad_tag(9, true);
    EMBER_CHECK_EQ(pass.tag.dw[0], tag.lo);
    EMBER_CHECK_EQ(pass.tag.dw[1], tag.hi);
    EMBER_CHECK_EQ(pass.tag.dw[0] & 0xFFFFu, 0x8009u);
    // TEX0 TEX1 MIPTBP1 MIPTBP2 CLAMP ALPHA TEST ZBUF PRIM
    const u64 addresses[9] = { 0x06, 0x14, 0x34, 0x36, 0x08, 0x42, 0x47, 0x4E, 0x00 };
    for (u32 i = 0; i < 9; ++i)
    {
        EMBER_CHECK_EQ(pass.regs[i].dw[0], 0x1111u * (i + 1));
        EMBER_CHECK_EQ(pass.regs[i].dw[1], addresses[i]);
    }
    // Displace rewrites a pass's PRIM by its place: kStaticLitPassPrim is PRIM's.
    EMBER_CHECK_EQ(pass.regs[vu::kStaticLitPassPrim].dw[1], static_cast<u64>(gs::Reg::Prim));
}

EMBER_TEST(StaticLitBatches, PassBlendsAndPrims)
{
    // ALPHA: A bits 0-1, B 2-3, C 4-5, D 6-7, FIX 32-39 (Cs 0, Cd 1, 0 2; As 0, Ad 1, FIX 2).
    EMBER_CHECK_EQ(vu::static_lit_alpha(renderer::PassBlend::MultiplyDest, 0), 0x89u);            // (Cd - 0) * As + 0
    EMBER_CHECK_EQ(vu::static_lit_alpha(renderer::PassBlend::Add, 64), 0x68u | (64ull << 32));    // (Cs - 0) * FIX + Cd
    EMBER_CHECK_EQ(vu::static_lit_alpha(renderer::PassBlend::Alpha, 0), 0x44u | (0x80ull << 32)); // (Cs - Cd) * As + Cd

    // PRIM: triangles (3), Gouraud (IIP, bit 3), TME bit 4, ABE bit 6, STQ (FST 0).
    EMBER_CHECK_EQ(vu::static_lit_prim(false, renderer::PassBlend::Opaque), 0x0Bu);
    EMBER_CHECK_EQ(vu::static_lit_prim(true, renderer::PassBlend::Opaque), 0x1Bu);
    EMBER_CHECK_EQ(vu::static_lit_prim(true, renderer::PassBlend::Add), 0x5Bu);
}
