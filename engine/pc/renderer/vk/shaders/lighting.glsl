// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: lighting.glsl
// Brief: renderer/lighting.hpp's per-vertex formula (D-63), as VU1's lit programs compute it
//        (lit_draw.vush): the hemisphere ambient, the directional light and four point lights, in
//        the draw's model space. Included by the lit 3D vertex shaders (static_mesh.vert,
//        displaced.vert) after their Draw block, which names its instance `draw` and starts with
//        the members below.
// ================================================================================================

// The light a vertex at `position` with unit normal `n` (model space) gets, 1.0 = full.
vec3 light_vertex(vec3 position, vec3 n)
{
    vec3 lit = draw.ground.xyz + draw.sky_delta.xyz * (dot(n, draw.up.xyz) * 0.5 + 0.5);
    lit += draw.directional.xyz * max(dot(n, draw.to_light.xyz), 0.0);

    for (int i = 0; i < 4; ++i)
    {
        const vec3 d = draw.point_position[i].xyz - position;
        const float distance_sq = dot(d, d);
        const float falloff = max(1.0 - distance_sq * draw.point_position[i].w, 0.0);
        const float facing = distance_sq > 0.0 ? max(dot(n, d), 0.0) * inversesqrt(distance_sq) : 0.0;
        lit += draw.point_color[i].xyz * (facing * falloff);
    }
    return lit;
}
