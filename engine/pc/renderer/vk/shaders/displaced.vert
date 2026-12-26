// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: displaced.vert
// Brief: A displaced surface's point (R6, D-66), as the PS2's Displace program computes it
//        (renderer/displacement.hpp): moved out along the surface's normal by its height, the
//        normal rebuilt from its gradients, lit (lighting.glsl), the colour out in the GS scale over
//        255. static_mesh.frag draws the passes.
//
// The vertex buffer holds the level's points in grid order, (n + 1) a row, as ember-tex bakes them
// (four s16 lanes: height, gradient along u, gradient along v, 0, each value / 32768, as VU1's
// itof15 reads them); the point's grid position is its index.
// ================================================================================================
#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in ivec4 in_point;

// static_mesh.vert's Draw block (renderer::ModelLights, the material scale), then the surface's
// shape at the draw's height and level (renderer::DisplacedShape).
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
    vec4 material; // renderer::displaced_material_scale: lit * this = the GS colour

    vec4 origin;   // grid (0, 0) before displacement
    vec4 step_u;   // from a point to the next along u
    vec4 step_v;   // ...along v
    vec4 displace; // the normal times the height
    vec4 slope_u;  // added to the normal per unit of the gradient along u
    vec4 slope_v;  // ...along v
    vec4 normal;   // the surface's normal
    vec4 grid;     // x: points a row (n + 1); y: ST from a point to the next (1 / n)
} draw;

#include "lighting.glsl"

layout(location = 0) noperspective out vec4 out_color; // the GS colour / 255
layout(location = 1) out vec2 out_uv;

const float kLaneScale = 1.0 / 32768.0;

void main()
{
    const int points = int(draw.grid.x);
    const float i = float(gl_VertexIndex % points);
    const float j = float(gl_VertexIndex / points);
    const vec3 lanes = vec3(in_point.xyz) * kLaneScale;

    const vec3 position = draw.origin.xyz + draw.step_u.xyz * i + draw.step_v.xyz * j + draw.displace.xyz * lanes.x;
    const vec3 n = normalize(draw.normal.xyz + draw.slope_u.xyz * lanes.y + draw.slope_v.xyz * lanes.z);
    const vec3 lit = light_vertex(position, n);

    const vec4 shaded = clamp(vec4(lit, 1.0) * draw.material, 0.0, 255.0);
    out_color = floor(shaded + 0.5) / 255.0;
    out_uv = vec2(i, j) * draw.grid.y;
    gl_Position = draw.model_view_projection * vec4(position, 1.0);
}
