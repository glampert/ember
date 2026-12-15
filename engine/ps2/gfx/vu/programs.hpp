// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: programs.hpp
// Brief: The engine's VU1 programs as linked (vu1progs/*.vusl): the table vu::ProgramManager
//        takes, the canvas and StaticTest batch layouts the EE writes, and the viewport of a GS
//        device. PS2 only.
// ================================================================================================
#pragma once

#include "ember/engine/ps2/gfx/vu/frame_constants.hpp"
#include "ember/engine/ps2/gfx/vu/program_manager.hpp"

namespace ember::gfx::gs
{
class Device;
}

namespace ember::gfx::vu
{

// Writes every program's code back from the D-cache and initializes `manager` with the table,
// the clipper and its address. False (logged) when they do not fit micro memory.
bool init_programs(ProgramManager& manager);

// The device's draw buffers as a viewport: the picture's centre in the window, its size, and its
// depth format's largest value.
Viewport viewport(const gs::Device& device);

// CanvasTriangles' batch (canvas_triangles.vusl), at XTOP: qword 0's w lane the vertex count, qword
// 1 the GIF tag, then two qwords a vertex (colour, position); the program builds its packet after.
constexpr u32 kCanvasHeadQwords = 2;
constexpr u32 kCanvasVertexQwords = 2;
u32 canvas_max_vertices(); // the largest count the double-buffer half holds

// StaticTest's batch (static_test.vusl), at XTOP: qword 0's w lane the vertex count (whole
// triangles), then four qwords a vertex (position, ST, colour as floats, a free qword).
constexpr u32 kStaticHeadQwords = 1;
constexpr u32 kStaticVertexQwords = 4;
u32 static_max_vertices();

} // namespace ember::gfx::vu
