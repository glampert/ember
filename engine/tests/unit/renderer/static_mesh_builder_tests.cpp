// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: static_mesh_builder_tests.cpp
// Brief: make_cube_grid: its counts, faces, uv and winding.
// ================================================================================================

#include "ember/engine/math/vector.hpp"
#include "ember/engine/renderer/static_mesh_builder.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;
using namespace ember::renderer;

EMBER_TEST(StaticMeshBuilder, CubeGridCounts)
{
    Array<StaticMeshVertex> vertices;
    Array<u16> indices;
    EMBER_REQUIRE(make_cube_grid(2, 1.5f, mem::Tag::Tests, vertices, indices));
    EMBER_CHECK_EQ(vertices.size(), cube_grid_vertex_count(2));
    EMBER_CHECK_EQ(vertices.size(), 54u); // 6 faces of 3 x 3
    EMBER_CHECK_EQ(indices.size(), cube_grid_index_count(2));
    EMBER_CHECK_EQ(indices.size(), 144u); // 6 faces of 4 quads of 2 triangles

    Array<StaticMeshVertex> none;
    Array<u16> no_indices;
    EMBER_CHECK(!make_cube_grid(0, 1.0f, mem::Tag::Tests, none, no_indices));
}

EMBER_TEST(StaticMeshBuilder, CubeGridFacesUvAndWinding)
{
    constexpr f32 kHalf = 1.5f;
    Array<StaticMeshVertex> vertices;
    Array<u16> indices;
    EMBER_REQUIRE(make_cube_grid(3, kHalf, mem::Tag::Tests, vertices, indices));

    // Every vertex on its face's plane, inside the cube, with a unit normal and uv in [0, 1].
    u32 off_face = 0;
    for (const StaticMeshVertex& v : vertices)
    {
        const f32 along = dot(v.position, v.normal);
        const bool inside = v.position.x >= -kHalf - 1e-4f && v.position.x <= kHalf + 1e-4f &&
                            v.position.y >= -kHalf - 1e-4f && v.position.y <= kHalf + 1e-4f &&
                            v.position.z >= -kHalf - 1e-4f && v.position.z <= kHalf + 1e-4f;
        const bool uv_ok = v.uv.x >= 0.0f && v.uv.x <= 1.0f && v.uv.y >= 0.0f && v.uv.y <= 1.0f;
        off_face += (along > kHalf - 1e-4f && along < kHalf + 1e-4f && inside && uv_ok && length(v.normal) > 0.999f &&
                     length(v.normal) < 1.001f)
                        ? 0u
                        : 1u;
    }
    EMBER_CHECK_EQ(off_face, 0u);

    // Counter-clockwise seen from outside: each triangle's face normal points along its normals.
    u32 clockwise = 0;
    for (u32 i = 0; i < indices.size(); i += 3)
    {
        const StaticMeshVertex& a = vertices[indices[i]];
        const StaticMeshVertex& b = vertices[indices[i + 1]];
        const StaticMeshVertex& c = vertices[indices[i + 2]];
        clockwise += dot(cross(b.position - a.position, c.position - a.position), a.normal) > 0.0f ? 0u : 1u;
    }
    EMBER_CHECK_EQ(clockwise, 0u);

    // The +x face (the first) starts at its top-left seen from outside: +y, +z, at uv 0.
    EMBER_CHECK_EQ(vertices[0].normal.x, 1.0f);
    EMBER_CHECK_NEAR(vertices[0].position.y, kHalf, 1e-5f);
    EMBER_CHECK_NEAR(vertices[0].position.z, kHalf, 1e-5f);
    EMBER_CHECK_EQ(vertices[0].uv.x, 0.0f);
    EMBER_CHECK_EQ(vertices[0].uv.y, 0.0f);
}
