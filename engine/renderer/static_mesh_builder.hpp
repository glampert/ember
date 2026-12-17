// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: static_mesh_builder.hpp
// Brief: Static meshes built in code, for samples and tests until cooked meshes arrive (M4).
//
//   Array<StaticMeshVertex> vertices;
//   Array<u16> indices;
//   make_cube_grid(4, 1.0f, mem::Tag::Game, vertices, indices);
//   const StaticMeshId cube = renderer.create_static_mesh({ vertices, indices });
//
//   make_cube_face(CubeFace::PosZ, 8, 1.0f, mem::Tag::Game, vertices, indices); // one face
//   const TangentFrame frame = cube_face_frame(CubeFace::PosZ);              // its tangent space
// ================================================================================================
#pragma once

#include "ember/engine/containers/array.hpp"
#include "ember/engine/mem/tag.hpp"
#include "ember/engine/renderer/types.hpp"

namespace ember::renderer
{

// A cube centred on the origin, `half_extent` from the centre to each face, each face `cells` by
// `cells` quads (two triangles each, counter-clockwise seen from outside) with its own vertices:
// the face's normal, white, and uv from 0 to 1 across the face (u to the face's right, v down,
// seen from outside with +y up, or towards -z for the top and bottom faces). Faces in the order
// +x, -x, +y, -y, +z, -z. Initializes `vertices` and `indices` with `tag`; false if `cells` is 0,
// the indices would not fit u16, or memory ran out.
bool make_cube_grid(u32 cells, f32 half_extent, mem::Tag tag, Array<StaticMeshVertex>& vertices, Array<u16>& indices);

// A cube's faces, in make_cube_grid's order.
enum class CubeFace : u8
{
    PosX,
    NegX,
    PosY,
    NegY,
    PosZ,
    NegZ,
    Count,
};

constexpr u32 kCubeFaces = static_cast<u32>(CubeFace::Count);

// One face of make_cube_grid's cube, the same vertices and triangles, so each face can be drawn
// with its own material (a palette lit for that face's tangent space). Same failures.
bool make_cube_face(CubeFace face, u32 cells, f32 half_extent, mem::Tag tag, Array<StaticMeshVertex>& vertices,
                    Array<u16>& indices);

// The face's tangent space: tangent along +u (the face's right), bitangent up the image (towards
// -v), normal out of the cube.
TangentFrame cube_face_frame(CubeFace face);

// What make_cube_grid makes.
constexpr u32 cube_grid_vertex_count(u32 cells)
{
    return 6 * (cells + 1) * (cells + 1);
}

constexpr u32 cube_grid_index_count(u32 cells)
{
    return 6 * cells * cells * 6;
}

// What make_cube_face makes.
constexpr u32 cube_face_vertex_count(u32 cells)
{
    return (cells + 1) * (cells + 1);
}

constexpr u32 cube_face_index_count(u32 cells)
{
    return cells * cells * 6;
}

} // namespace ember::renderer
