// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: static_mesh.frag
// Brief: One pass of a static mesh's material, as the GS draws it (D-63): its texture (texel.glsl)
//        Modulated by or Decaled over the lit vertex colour, all in the GS scale (128 = 1.0), then
//        written for the pass's blend. The PC's render target is RGBA8, so the shader rescales:
//
//        Opaque        rgb = Cs                              (no blend)
//        Alpha         rgb = Cs, a = min(As, 1)              SRC_ALPHA, ONE_MINUS_SRC_ALPHA
//        MultiplyDest  rgb = a = As / 2 (As up to ~2)        src * DST_COLOR + dst * SRC_ALPHA
//                      = Cd * As, as the GS's (Cd - 0) * As + 0, exact to As = 2
//        Add           rgb = Cs * FIX                        ONE, ONE (the sum clamps as COLCLAMP)
//
//        The GS extrapolates Alpha past As = 1; the PC clamps it there.
// ================================================================================================
#version 450
#extension GL_GOOGLE_include_directive : require

layout(set = 0, binding = 0) uniform sampler2D rgba_texture;
layout(set = 0, binding = 1) uniform usampler2D index_texture;
layout(set = 0, binding = 2) uniform sampler2D palette;

#include "texel.glsl"

layout(push_constant) uniform Pass
{
    ivec4 texture_mode;    // x: 0 untextured, 1 RGBA, 2 indexed; y: bilinear; z, w: clamp in u, v
    ivec4 pass_mode;       // x: 0 Modulate, 1 Decal; y: renderer::PassBlend
    vec4 texture_size_fix; // xy: the texture's size; z: FIX / 128
    ivec4 mip;             // x: levels; y: renderer::MipFilter; z: K in sixteenths
} pass;

layout(location = 0) noperspective in vec4 in_color;
layout(location = 1) in vec2 in_uv;

layout(location = 0) out vec4 out_color;

const int kOpaque = 0;
const int kAlpha = 1;
const int kMultiplyDest = 2;

void main()
{
    const vec4 vertex = in_color * 255.0;
    vec4 source = vertex;

    if (pass.texture_mode.x != 0)
    {
        // Normalized ST over the texture: the GS's U = S * width, its texel centres at + 0.5. The
        // GS's LOD is log2(1 / Q) + K, and gl_FragCoord.w is its Q: 1 / w, across the screen.
        const ivec2 size = ivec2(pass.texture_size_fix.xy);
        const float lod = -log2(gl_FragCoord.w) + float(pass.mip.z) / 16.0;
        const vec4 texel = sample_mip(in_uv * vec2(size), size, pass.texture_mode.x == 2, pass.texture_mode.y != 0,
                                      bvec2(pass.texture_mode.z != 0, pass.texture_mode.w != 0), pass.mip.xy, lod) *
                           255.0;
        source = pass.pass_mode.x == 1 ? texel : min(texel * vertex / 128.0, vec4(255.0));
    }

    const int blend = pass.pass_mode.y;
    if (blend == kOpaque)
    {
        out_color = vec4(source.rgb / 255.0, 1.0);
    }
    else if (blend == kAlpha)
    {
        out_color = vec4(source.rgb / 255.0, min(source.a / 128.0, 1.0));
    }
    else if (blend == kMultiplyDest)
    {
        out_color = vec4(source.a / 256.0);
    }
    else
    {
        out_color = vec4(min(source.rgb * pass.texture_size_fix.z, vec3(255.0)) / 255.0, 0.0);
    }
}
