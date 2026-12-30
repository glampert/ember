// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: sprite.vert
// Brief: A canvas sprite's rectangle (renderer::Canvas::sprite and rect, and the boot splash): six
//        vertices made from gl_VertexIndex, no vertex buffer. sprite.frag maps each pixel to its
//        texel from the same constants.
// ================================================================================================
#version 450

layout(push_constant) uniform Constants
{
    vec4 rect;         // x, y, width, height in target pixels
    vec4 uv;           // x, y, width, height in texels
    vec4 color;        // the modulating colour, 0 to 1
    vec2 pixel_to_ndc; // 2 / target size
    vec2 texture_size; // in texels
    ivec4 mode;        // x: 0 untextured, 1 RGBA, 2 indexed; y: bilinear; z, w: clamp in u, v
    ivec4 mip;         // x: levels; y: renderer::MipFilter; z: K in sixteenths (sprite.frag)
} constants;

const vec2 kCorners[6] = vec2[](vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(0.0, 1.0),
                                vec2(0.0, 1.0), vec2(1.0, 0.0), vec2(1.0, 1.0));

void main()
{
    const vec2 corner = kCorners[gl_VertexIndex];
    const vec2 position = constants.rect.xy + corner * constants.rect.zw;

    gl_Position = vec4(position * constants.pixel_to_ndc - 1.0, 0.0, 1.0);
}
