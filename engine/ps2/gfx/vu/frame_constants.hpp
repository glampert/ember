// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: frame_constants.hpp
// Brief: Filling the VU1 frame constants (layout.hpp) and sending them through the display list.
//        Host-safe: the mapping maths and the commands are tested on both platforms.
//
//   vu::FrameConstants frame;
//   vu::init_frame_constants(frame);
//   vu::set_canvas_mapping(frame, { 1, 1 }, { origin_x, origin_y });
//   vu::set_view_projection(frame, view_projection, viewport);
//   vu::write_frame_constants(list, frame);    // once a frame, before any program runs
//   ...
//   vu::set_view_projection(frame, other_view, viewport);
//   vu::write_view_projection(list, frame);    // mid-frame: keeps the window state
// ================================================================================================
#pragma once

#include "ember/engine/ps2/gfx/dma/display_list.hpp"
#include "ember/engine/ps2/gfx/vu/layout.hpp"

namespace ember::gfx::vu
{

// Where the picture lies in the GS window, and the depth range.
struct Viewport
{
    f32 center_x = 2048.0f; // window coordinates of the picture's centre
    f32 center_y = 2048.0f;
    f32 width = 640.0f; // the draw buffer's pixels across and its lines (FRAME mode: half the picture)
    f32 height = 448.0f;
    f32 depth_max = 65535.0f; // the depth buffer's largest value: the near plane (ZTEST GEQUAL)
};

// The clipper's constants, the window state, the null tag, StaticLit's window tag (PACKED ST,
// RGBAQ, XYZ2 with no PRIM: each pass sets it), an identity view-projection and canvas mapping.
void init_frame_constants(FrameConstants& frame);

// `view_projection` from math::perspective() and a view (D-39: z/w +1 near to -1 far, NDC +y
// down), with the screen scaled to its share of the 4096-unit GS window so the clip space the
// programs judge is the guard band (rendering.md §1.4); the GS mapping takes clip / w back to the
// window, and z to depth_max .. 0.
void set_view_projection(FrameConstants& frame, const Mat4& view_projection, const Viewport& viewport);

// CanvasTriangles: a canvas pixel (x, y) lands at offset + (x, y) * scale in the window.
void set_canvas_mapping(FrameConstants& frame, Vec2 scale, Vec2 offset);

// The whole frame block, after a FLUSHE (no program may be reading it), with VIF1's BASE and
// OFFSET for the double buffer. Resets the window state: once a frame, before any program runs.
void write_frame_constants(dma::DisplayList& list, const FrameConstants& frame);

// Mid-frame: the view-projection and GS mapping only, after a FLUSHE, keeping the window state.
void write_view_projection(dma::DisplayList& list, const FrameConstants& frame);

} // namespace ember::gfx::vu
