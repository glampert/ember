// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: static_mesh_builder_tests.cpp
// Brief: make_cube_grid and make_cube_face: counts, faces, uv, winding and tangent frames.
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

EMBER_TEST(StaticMeshBuilder, CubeFacesMakeTheGrid)
{
    constexpr u32 kCells = 3;
    Array<StaticMeshVertex> grid;
    Array<u16> grid_indices;
    EMBER_REQUIRE(make_cube_grid(kCells, 1.25f, mem::Tag::Tests, grid, grid_indices));

    // Each face is the grid's slice for it, its indices rebased to the face's first vertex.
    u32 mismatched = 0;
    for (u32 f = 0; f < kCubeFaces; ++f)
    {
        Array<StaticMeshVertex> vertices;
        Array<u16> indices;
        EMBER_REQUIRE(make_cube_face(static_cast<CubeFace>(f), kCells, 1.25f, mem::Tag::Tests, vertices, indices));
        EMBER_CHECK_EQ(vertices.size(), cube_face_vertex_count(kCells));
        EMBER_CHECK_EQ(indices.size(), cube_face_index_count(kCells));

        const u32 first_vertex = f * cube_face_vertex_count(kCells);
        const u32 first_index = f * cube_face_index_count(kCells);
        for (u32 i = 0; i < vertices.size(); ++i)
        {
            const StaticMeshVertex& a = vertices[i];
            const StaticMeshVertex& b = grid[first_vertex + i];
            mismatched += (a.position.x == b.position.x && a.position.y == b.position.y &&
                           a.position.z == b.position.z && a.normal.x == b.normal.x && a.normal.y == b.normal.y &&
                           a.normal.z == b.normal.z && a.uv.x == b.uv.x && a.uv.y == b.uv.y)
                              ? 0u
                              : 1u;
        }
        for (u32 i = 0; i < indices.size(); ++i)
        {
            mismatched += indices[i] + first_vertex == grid_indices[first_index + i] ? 0u : 1u;
        }
    }
    EMBER_CHECK_EQ(mismatched, 0u);

    Array<StaticMeshVertex> none;
    Array<u16> no_indices;
    EMBER_CHECK(!make_cube_face(CubeFace::PosX, 0, 1.0f, mem::Tag::Tests, none, no_indices));
    EMBER_CHECK(!make_cube_face(CubeFace::Count, 2, 1.0f, mem::Tag::Tests, none, no_indices));
}

EMBER_TEST(StaticMeshBuilder, CubeFaceFrames)
{
    constexpr u32 kCells = 2;
    for (u32 f = 0; f < kCubeFaces; ++f)
    {
        const CubeFace face = static_cast<CubeFace>(f);
        const TangentFrame frame = cube_face_frame(face);

        Array<StaticMeshVertex> vertices;
        Array<u16> indices;
        EMBER_REQUIRE(make_cube_face(face, kCells, 1.0f, mem::Tag::Tests, vertices, indices));

        // Unit and right-handed: tangent x bitangent is the normal, which is the mesh's.
        const Vec3 n = cross(frame.tangent, frame.bitangent);
        EMBER_CHECK_NEAR(length(frame.tangent), 1.0f, 1e-6f);
        EMBER_CHECK_NEAR(length(frame.bitangent), 1.0f, 1e-6f);
        EMBER_CHECK_NEAR(n.x, frame.normal.x, 1e-6f);
        EMBER_CHECK_NEAR(n.y, frame.normal.y, 1e-6f);
        EMBER_CHECK_NEAR(n.z, frame.normal.z, 1e-6f);
        EMBER_CHECK_NEAR(dot(frame.normal, vertices[0].normal), 1.0f, 1e-6f);

        // The tangent is the way u grows, the bitangent the way v shrinks: vertex 1 is one column
        // right of vertex 0, vertex (cells + 1) one row down.
        const Vec3 du = vertices[1].position - vertices[0].position;
        const Vec3 dv = vertices[kCells + 1].position - vertices[0].position;
        EMBER_CHECK(vertices[1].uv.x > vertices[0].uv.x);
        EMBER_CHECK(vertices[kCells + 1].uv.y > vertices[0].uv.y);
        EMBER_CHECK_NEAR(dot(normalize(du), frame.tangent), 1.0f, 1e-6f);
        EMBER_CHECK_NEAR(dot(normalize(dv), frame.bitangent), -1.0f, 1e-6f);
    }
}
