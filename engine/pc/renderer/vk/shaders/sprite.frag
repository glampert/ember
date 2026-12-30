// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: sprite.frag
// Brief: A canvas sprite as the GS draws one (renderer::Canvas::sprite and rect, and the splash).
//
// The texel a pixel samples follows the GS: the sprite's first pixel samples its first texel's
// centre (UV + 0.5), and each pixel on steps by uv.size / rect.size. Fetching, addressing and
// filtering are texel.glsl's. Texels and palettes are in the GS scale (alpha 0x80 = 1.0, D-61):
// their alpha is rescaled to UNORM here. MODULATE multiplies by the sprite's colour (1.0 =
// identity).
// ================================================================================================
#version 450
#extension GL_GOOGLE_include_directive : require

layout(set = 0, binding = 0) uniform sampler2D rgba_texture;
layout(set = 0, binding = 1) uniform usampler2D index_texture;
layout(set = 0, binding = 2) uniform sampler2D palette;

#include "texel.glsl"

layout(push_constant) uniform Constants
{
    vec4 rect;
    vec4 uv;
    vec4 color;
    vec2 pixel_to_ndc;
    vec2 texture_size;
    ivec4 mode;
    ivec4 mip;
} constants;

layout(location = 0) out vec4 out_color;

void main()
{
    if (constants.mode.x == 0)
    {
        out_color = constants.color;
        return;
    }

    // The pixel's offset in the sprite (its centre is + 0.5), to the texel coordinate the GS gives
    // it: the first pixel at the first texel's centre.
    const vec2 pixel = gl_FragCoord.xy - 0.5 - constants.rect.xy;
    const vec2 texel = constants.uv.xy + 0.5 + pixel * (constants.uv.zw / constants.rect.zw);

    // A sprite's Q is 1, so its LOD is K alone (its texels a pixel).
    const float lod = float(constants.mip.z) / 16.0;
    const vec4 stored = sample_mip(texel, ivec2(constants.texture_size), constants.mode.x == 2, constants.mode.y != 0,
                                   bvec2(constants.mode.z != 0, constants.mode.w != 0), constants.mip.xy, lod);
    const vec4 texture_color = vec4(stored.rgb, stored.a * (255.0 / 128.0));

    out_color = texture_color * constants.color;
}
