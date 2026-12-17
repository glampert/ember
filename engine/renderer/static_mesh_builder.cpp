// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: static_mesh_builder.cpp
// Brief: The cube grid.
// ================================================================================================

#include "ember/engine/renderer/static_mesh_builder.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/math/vector.hpp"

namespace ember::renderer
{
namespace
{

// A face: its normal, and the directions u and v run across it (right and down, seen from outside).
struct Face
{
    Vec3 normal;
    Vec3 right;
    Vec3 down;
};

constexpr Face kFaces[6] = {
    { { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -1.0f }, { 0.0f, -1.0f, 0.0f } },  // +x
    { { -1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, -1.0f, 0.0f } },  // -x
    { { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } },    // +y
    { { 0.0f, -1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -1.0f } },  // -y
    { { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, -1.0f, 0.0f } },   // +z
    { { 0.0f, 0.0f, -1.0f }, { -1.0f, 0.0f, 0.0f }, { 0.0f, -1.0f, 0.0f } }, // -z
};

// Appends one face's vertices and triangles; the arrays have room.
void append_face(const Face& face, u32 cells, f32 half_extent, Array<StaticMeshVertex>& vertices, Array<u16>& indices)
{
    const u32 first = vertices.size();
    const u32 side = cells + 1;
    const f32 step = 2.0f / static_cast<f32>(cells);

    // The face's top-left corner seen from outside, then rows down and columns right.
    for (u32 row = 0; row < side; ++row)
    {
        for (u32 column = 0; column < side; ++column)
        {
            const f32 across = -1.0f + step * static_cast<f32>(column);
            const f32 down = -1.0f + step * static_cast<f32>(row);

            StaticMeshVertex vertex;
            vertex.position = (face.normal + face.right * across + face.down * down) * half_extent;
            vertex.normal = face.normal;
            vertex.uv = { static_cast<f32>(column) / static_cast<f32>(cells),
                          static_cast<f32>(row) / static_cast<f32>(cells) };
            vertices.push_back(vertex);
        }
    }

    // Each quad as two triangles, counter-clockwise seen from outside: right is +x on screen
    // and down is -y, so (top-left, bottom-left, top-right) turns counter-clockwise.
    for (u32 row = 0; row < cells; ++row)
    {
        for (u32 column = 0; column < cells; ++column)
        {
            const u16 top_left = static_cast<u16>(first + row * side + column);
            const u16 top_right = static_cast<u16>(top_left + 1);
            const u16 bottom_left = static_cast<u16>(top_left + side);
            const u16 bottom_right = static_cast<u16>(bottom_left + 1);

            indices.push_back(top_left);
            indices.push_back(bottom_left);
            indices.push_back(top_right);
            indices.push_back(top_right);
            indices.push_back(bottom_left);
            indices.push_back(bottom_right);
        }
    }
}

bool init_arrays(u32 vertex_count, u32 index_count, mem::Tag tag, Array<StaticMeshVertex>& vertices,
                 Array<u16>& indices)
{
    if (!vertices.init(vertex_count, tag) || !indices.init(index_count, tag))
    {
        vertices.shutdown();
        indices.shutdown();
        return false;
    }
    return true;
}

} // namespace

bool make_cube_grid(u32 cells, f32 half_extent, mem::Tag tag, Array<StaticMeshVertex>& vertices, Array<u16>& indices)
{
    if (cells == 0 || cube_grid_vertex_count(cells) > 0x10000u)
    {
        return false;
    }
    if (!init_arrays(cube_grid_vertex_count(cells), cube_grid_index_count(cells), tag, vertices, indices))
    {
        return false;
    }

    for (const Face& face : kFaces)
    {
        append_face(face, cells, half_extent, vertices, indices);
    }
    return true;
}

bool make_cube_face(CubeFace face, u32 cells, f32 half_extent, mem::Tag tag, Array<StaticMeshVertex>& vertices,
                    Array<u16>& indices)
{
    if (face >= CubeFace::Count || cells == 0 || cube_face_vertex_count(cells) > 0x10000u)
    {
        return false;
    }
    if (!init_arrays(cube_face_vertex_count(cells), cube_face_index_count(cells), tag, vertices, indices))
    {
        return false;
    }

    append_face(kFaces[static_cast<u32>(face)], cells, half_extent, vertices, indices);
    return true;
}

TangentFrame cube_face_frame(CubeFace face)
{
    EMBER_ASSERT(face < CubeFace::Count);
    const Face& f = kFaces[static_cast<u32>(face)];
    return { f.right, f.down * -1.0f, f.normal };
}

} // namespace ember::renderer
