// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: present.vert
// Brief: The present pass: one triangle covering the viewport (the frame's fitted rectangle in
//        the window), with 0..1 coordinates across it.
// ================================================================================================
#version 450

layout(location = 0) out vec2 out_uv;

void main()
{
    const vec2 uv = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));

    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
    out_uv = uv;
}
