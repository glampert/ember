// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: present.frag
// Brief: The present pass: the frame, sampled with the nearest filter, opaque.
// ================================================================================================
#version 450

layout(set = 0, binding = 0) uniform sampler2D frame;

layout(location = 0) in vec2 in_uv;

layout(location = 0) out vec4 out_color;

void main()
{
    out_color = vec4(texture(frame, in_uv).rgb, 1.0);
}
