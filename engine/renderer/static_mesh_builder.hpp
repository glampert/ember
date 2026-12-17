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

// What make_cube_grid makes.
constexpr u32 cube_grid_vertex_count(u32 cells)
{
    return 6 * (cells + 1) * (cells + 1);
}

constexpr u32 cube_grid_index_count(u32 cells)
{
    return 6 * cells * cells * 6;
}

} // namespace ember::renderer
