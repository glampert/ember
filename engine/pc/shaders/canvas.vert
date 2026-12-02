// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: canvas.vert
// Brief: Canvas triangles: pixel positions (origin top-left, y down) to clip space.
// ================================================================================================
#version 450

layout(push_constant) uniform Constants
{
    vec2 pixel_to_ndc; // 2 / canvas size
} constants;

layout(location = 0) in vec2 in_position;
layout(location = 1) in vec4 in_color;

layout(location = 0) out vec4 out_color;

void main()
{
    // Vulkan's clip space has y down, as the canvas does.
    gl_Position = vec4(in_position * constants.pixel_to_ndc - 1.0, 0.0, 1.0);
    out_color = in_color;
}
