// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: types.hpp
// Brief: Renderer value types shared by the common renderer and the platform backends.
// ================================================================================================
#pragma once

#include "ember/engine/math/types.hpp"
#include "ember/engine/types.hpp"

namespace ember::renderer
{

// TODO(M3): carry the frame buffer format (CT32/CT24/CT16), the depth buffer format
// (Z32/Z24/Z16) and the display mode (rendering.md §1.1, gs::DisplayMode) here.
struct Config
{
    u16 width = 640;
    u16 height = 448;
};

// A 2D vertex: position in pixels (origin at the top-left corner, y down) and a colour with
// alpha in the platform's native scale (Color::opaque / Color::translucent).
struct CanvasVertex
{
    Vec2 position;
    Color color;
};

static_assert(sizeof(CanvasVertex) == 12);

// Canvas capacity per frame. Fixed storage: no containers or heap before milestone M1.
constexpr u32 kMaxCanvasVertices = 3 * 256;

// One frame as the backend consumes it. Engine-internal.
struct FrameData
{
    Color clear_color;
    const CanvasVertex* vertices;
    u32 vertex_count; // A multiple of 3: a triangle list.
};

} // namespace ember::renderer
