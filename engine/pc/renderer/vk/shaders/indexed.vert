// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: indexed.vert
// Brief: A palettized image drawn as one rectangle (the boot splash): six vertices made from
//        gl_VertexIndex, no vertex buffer. Passes texel coordinates for indexed.frag.
// ================================================================================================
#version 450

layout(push_constant) uniform Constants
{
    vec4 rect;         // x, y, width, height in canvas pixels
    vec2 pixel_to_ndc; // 2 / canvas size
    vec2 image_size;   // in texels
} constants;

layout(location = 0) out vec2 out_texel;

const vec2 kCorners[6] = vec2[](vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(0.0, 1.0),
                                vec2(0.0, 1.0), vec2(1.0, 0.0), vec2(1.0, 1.0));

void main()
{
    const vec2 corner = kCorners[gl_VertexIndex];
    const vec2 position = constants.rect.xy + corner * constants.rect.zw;

    gl_Position = vec4(position * constants.pixel_to_ndc - 1.0, 0.0, 1.0);
    out_texel = corner * constants.image_size;
}
