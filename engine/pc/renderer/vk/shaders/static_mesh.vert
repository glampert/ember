// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: static_mesh.vert
// Brief: A static mesh's vertex, lit as the PS2's StaticLit lights it (renderer/lighting.hpp, D-63):
//        the hemisphere ambient, the directional light and four point lights, in the draw's model
//        space, the colour out in the GS scale (128 = 1.0) over 255, rounded to the nearest as VU1's.
//
// The colour goes to the fragment shader without perspective correction: the GS interpolates
// Gouraud colours linearly across the screen.
// ================================================================================================
#version 450

layout(location = 0) in vec3 in_position;
layout(location = 1) in vec3 in_normal;
layout(location = 2) in vec2 in_uv;
layout(location = 3) in vec4 in_color; // RGBA8 UNORM: the native colour, 1.0 = 255

// The draw's constants (static_mesh.frag's too): renderer::ModelLights and the material scale.
layout(set = 0, binding = 3) uniform Draw
{
    mat4 model_view_projection; // the engine's rows as GLSL's columns: M * v is the engine's v * M
    vec4 up;
    vec4 ground;
    vec4 sky_delta;
    vec4 to_light;
    vec4 directional;
    vec4 point_position[4]; // w: 1 / r²
    vec4 point_color[4];
    vec4 material; // renderer::material_scale: lit * raw colour * this = the GS colour
} draw;

layout(location = 0) noperspective out vec4 out_color; // the GS colour / 255
layout(location = 1) out vec2 out_uv;

void main()
{
    const vec3 n = in_normal;
    vec3 lit = draw.ground.xyz + draw.sky_delta.xyz * (dot(n, draw.up.xyz) * 0.5 + 0.5);
    lit += draw.directional.xyz * max(dot(n, draw.to_light.xyz), 0.0);

    for (int i = 0; i < 4; ++i)
    {
        const vec3 d = draw.point_position[i].xyz - in_position;
        const float distance_sq = dot(d, d);
        const float falloff = max(1.0 - distance_sq * draw.point_position[i].w, 0.0);
        const float facing = distance_sq > 0.0 ? max(dot(n, d), 0.0) * inversesqrt(distance_sq) : 0.0;
        lit += draw.point_color[i].xyz * (facing * falloff);
    }

    const vec4 shaded = clamp(vec4(lit, 1.0) * (in_color * 255.0) * draw.material, 0.0, 255.0);
    out_color = floor(shaded + 0.5) / 255.0;
    out_uv = in_uv;
    gl_Position = draw.model_view_projection * vec4(in_position, 1.0);
}
