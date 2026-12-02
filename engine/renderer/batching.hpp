// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: batching.hpp
// Brief: Pure helpers for splitting triangle lists into batches, shared by the backends and the
//        host unit tests.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::renderer
{

// The vertex count of the next batch of a triangle list: at most max_vertices, rounded down to
// whole triangles. Returns 0 when no whole triangle remains or fits.
constexpr u32 next_triangle_batch(u32 remaining_vertices, u32 max_vertices)
{
    const u32 limit = remaining_vertices < max_vertices ? remaining_vertices : max_vertices;
    return limit - (limit % 3);
}

} // namespace ember::renderer
