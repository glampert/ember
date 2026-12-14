// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: splash.frag
// Brief: The boot splash's texels, as the GS reads its PSMT8 image through the CLUT: the 8-bit
//        index image, then the 256-entry palette (already linear and UNORM alpha). Point-sampled;
//        no filtering of indices.
// ================================================================================================
#version 450

layout(set = 0, binding = 0) uniform usampler2D indices;
layout(set = 0, binding = 1) uniform sampler2D palette;

layout(location = 0) in vec2 in_texel;

layout(location = 0) out vec4 out_color;

void main()
{
    const ivec2 size = textureSize(indices, 0);
    const ivec2 texel = clamp(ivec2(floor(in_texel)), ivec2(0), size - 1);
    const uint index = texelFetch(indices, texel, 0).r;

    out_color = texelFetch(palette, ivec2(int(index), 0), 0);
}
