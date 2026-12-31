// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: static_lit.cpp
// Brief: StaticLit's batches, draw header and pass blocks (static_lit.hpp).
// ================================================================================================

#include "ember/engine/ps2/gfx/vu/static_lit.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/ps2/gfx/gs/gif.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"

#include <cstring>

namespace ember::gfx::vu
{
namespace
{

Vec4 vec4(const Vec3& v, f32 w)
{
    return { v.x, v.y, v.z, w };
}

void store(Qword& out, u64 value, gs::Reg reg)
{
    out.dw[0] = value;
    out.dw[1] = static_cast<u64>(reg);
}

} // namespace

void build_static_lit_batches(const renderer::StaticMeshDesc& desc, std::span<Qword> buffer,
                              std::span<StaticLitBatch> batches)
{
    const u32 index_count = static_cast<u32>(desc.indices.size());
    EMBER_ASSERT(index_count % 3 == 0);
    EMBER_ASSERT(buffer.size() >= static_lit_mesh_qwords(index_count) &&
                 batches.size() >= static_lit_batch_count(index_count));

    u32 at = 0;
    u32 batch = 0;
    for (u32 first = 0; first < index_count; first += kStaticLitBatchVertices, ++batch)
    {
        const u32 count = index_count - first < kStaticLitBatchVertices ? index_count - first : kStaticLitBatchVertices;

        batches[batch] = { at, kStaticLitCountQwords + count * kStaticLitVertexQwords };

        Qword& head = buffer[at];
        std::memset(static_cast<void*>(&head), 0, sizeof(head));
        head.sw[3] = count;
        at += kStaticLitCountQwords;

        for (u32 i = 0; i < count; ++i, at += kStaticLitVertexQwords)
        {
            const renderer::StaticMeshVertex& in = desc.vertices[desc.indices[first + i]];
            StaticLitVertex out;
            out.position = vec4(in.position, 1.0f);
            out.normal = vec4(in.normal, 0.0f);
            out.color = { static_cast<f32>(in.color.r), static_cast<f32>(in.color.g), static_cast<f32>(in.color.b),
                          static_cast<f32>(in.color.a) };
            out.st = { in.uv.x, in.uv.y, 0.0f, 0.0f };
            std::memcpy(static_cast<void*>(&buffer[at]), &out, sizeof(out));
        }
    }
}

void set_static_lit_draw(StaticLitDraw& draw, const Mat4& model_view_projection, const renderer::ModelLights& lights,
                         const Vec4& material)
{
    draw.model_view_projection = model_view_projection;
    draw.up = vec4(lights.up, 0.0f);
    draw.ground = vec4(lights.ground, 0.0f);
    draw.sky_delta = vec4(lights.sky_delta, 0.0f);
    draw.to_light = vec4(lights.to_light, 0.0f);
    draw.directional = vec4(lights.directional, 0.0f);
    for (u32 i = 0; i < kStaticLitPointLights; ++i)
    {
        const renderer::ModelPointLight& light = lights.points[i];
        draw.points[i].position = vec4(light.position, light.inv_radius_sq);
        draw.points[i].color = vec4(light.color, 0.0f);
    }
    draw.material = material;
    draw.pad[0] = 0;
    draw.pad[1] = 0;
    draw.pad[2] = 0;
    draw.pass_count = 0;
}

void set_static_lit_pass(StaticLitDraw& draw, u32 pass, const StaticLitPassRegisters& registers)
{
    EMBER_ASSERT(pass < kStaticLitPasses && pass == static_cast<u32>(draw.pass_count));

    StaticLitPass& out = draw.passes[pass];
    const gs::GifTag tag = gs::ad_tag(kStaticLitPassRegisters, true);
    out.tag.dw[0] = tag.lo;
    out.tag.dw[1] = tag.hi;
    store(out.regs[0], registers.tex0, gs::Reg::Tex0);
    store(out.regs[1], registers.tex1, gs::Reg::Tex1);
    store(out.regs[2], registers.miptbp1, gs::Reg::MipTbp1);
    store(out.regs[3], registers.miptbp2, gs::Reg::MipTbp2);
    store(out.regs[4], registers.clamp, gs::Reg::Clamp);
    store(out.regs[5], registers.alpha, gs::Reg::Alpha);
    store(out.regs[6], registers.test, gs::Reg::Test);
    store(out.regs[7], registers.zbuf, gs::Reg::Zbuf);
    store(out.regs[kStaticLitPassPrim], registers.prim, gs::Reg::Prim);
    draw.pass_count = static_cast<s32>(pass + 1);
}

u64 static_lit_alpha(renderer::PassBlend blend, u8 fix)
{
    using gs::BlendAlpha;
    using gs::BlendColor;
    switch (blend)
    {
    case renderer::PassBlend::Opaque: return gs::kAlphaStraight; // unused: PRIM.ABE is off
    case renderer::PassBlend::Alpha: return gs::kAlphaStraight;
    case renderer::PassBlend::MultiplyDest:
        return gs::alpha(BlendColor::Dest, BlendColor::Zero, BlendAlpha::Source, BlendColor::Zero, 0);
    case renderer::PassBlend::Add:
        return gs::alpha(BlendColor::Source, BlendColor::Zero, BlendAlpha::Fixed, BlendColor::Dest, fix);
    }
    return gs::kAlphaStraight;
}

u64 static_lit_prim(bool textured, renderer::PassBlend blend)
{
    return gs::prim({ .type = gs::PrimType::Triangle,
                      .shading = gs::Shading::Gouraud,
                      .textured = textured,
                      .blend = blend != renderer::PassBlend::Opaque,
                      .coords = gs::TexCoords::Stq });
}

} // namespace ember::gfx::vu
