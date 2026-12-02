// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: canvas.frag
// Brief: Canvas triangles: Gouraud-shaded vertex colour.
// ================================================================================================
#version 450

layout(location = 0) in vec4 in_color;

layout(location = 0) out vec4 out_color;

void main()
{
    out_color = in_color;
}
