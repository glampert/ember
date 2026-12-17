// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: layout.hpp
// Brief: The EE's side of the VU1 memory map every program shares (vu1progs/vu_memory.vush,
//        rendering.md §1.4): addresses, the frame constants' layout, and the clipper's constants.
//        Host-safe. On the PS2, programs.cpp checks all of it against the headers oxide-vusl
//        generates, so a layout changed on one side fails the build instead of mis-rendering.
//
// Ported from doom3-bfg-ps2: src/ps2/renderer/vu.h (docs/reuse.md).
// ================================================================================================
#pragma once

#include "ember/engine/math/types.hpp"
#include "ember/engine/types.hpp"

#include <cstddef>

namespace ember::gfx::vu
{

// Micro memory: 2048 64-bit instructions; MPG and MSCAL addresses are in that unit.
constexpr u32 kMicroMemoryInstructions = 2048;

// Data memory: 1024 qwords; addresses in qwords.
constexpr u32 kDataMemoryQwords = 1024;

constexpr u32 kFrameAddress = 0; // FrameConstants, 0-15 reserved
constexpr u32 kFrameRegionQwords = 16;
constexpr u32 kWorkAddress = 16; // the running program's spills, 16-39
constexpr u32 kInputBase = 40;   // the VIF1 double buffer: BASE, then OFFSET qwords a half
constexpr u32 kInputHalfQwords = 306;
constexpr u32 kWindowsAddress = 652; // two output windows: a tag, then 50 vertices of 3 qwords
constexpr u32 kWindowVertices = 50;
constexpr u32 kWindowQwords = 1 + 3 * kWindowVertices;
constexpr u32 kScratchAddress = 954; // 954-956
constexpr u32 kClipAddress = 957;    // the clipper's buffers, saves and spills, to the end

static_assert(kInputBase + 2 * kInputHalfQwords == kWindowsAddress, "the windows follow the double buffer");
static_assert(kWindowsAddress + 2 * kWindowQwords == kScratchAddress, "the scratch follows window B");

// The clipper's parameters, which reach it through the frame constants. A triangle survives the
// guard band judgement out to |x/w| and |y/w| of 0.8 (clip space times the screen's share of the
// 4096-unit GS window), the reach of the 12.4 window coordinates; the clipper cuts to that band.
constexpr f32 kGuardBandScale = 1.25f; // 1 / 0.8

// The clipper cuts this fraction of w inside each plane, so the survivors' own judgement agrees,
// and scales distances so a product of two clears the passes' -1/16 sign threshold.
constexpr f32 kClipShrink = 0.001f;
constexpr f32 kClipDistanceScale = 2048.0f * 2048.0f;

// The nearest a near plane may be. A plane distance is the difference of two floats of about the
// near distance's size, so it is 0 or a whole number of their ulps; from 1/8 up an ulp times
// kClipDistanceScale is at least 1/16, the ftoi4 step, so a corner is kept exactly when its
// distance is >= 0 and a pass adds at most one corner (the clipper's buffers hold that). Nearer,
// a corner just behind a plane can be kept and cut both, and the clipper writes past its buffers.
constexpr f32 kClipMinNear = 0.125f;

// vu_memory.vush's Frame, qword for qword (programs.cpp asserts it against the generated one).
struct alignas(16) FrameConstants
{
    Mat4 view_projection; // qwords 0-3: the rows, with the guard band's screen scale applied
    f32 gs_scale[3];      // qword 4: clip / w to GS window units, and depth
    f32 clip_shrink;      //          1 - kClipShrink
    f32 gs_offset[3];     // qword 5: the picture's centre in the window, the depth range's middle
    f32 clip_distance;    //          kClipDistanceScale
    f32 clip_scale[3];    // qword 6: the guard band judgement scale (xy), 1 for z
    f32 pad0;
    s32 window;      // qword 7: the window the next packet opens (the programs keep it)
    s32 window_step; //          the signed step to the other window
    u32 pad1[2];
    Qword null_tag;     // qword 8: NLOOP 0, EOP 1
    Qword window_tag;   // qword 9: StaticLit's window tag (PACKED ST, RGBAQ, XYZ2, no PRIM); NLOOP and EOP are the
                        // program's
    Vec4 canvas_scale;  // qword 10: CanvasTriangles' canvas pixels to window units (xy)
    Vec4 canvas_offset; // qword 11: the window position of the canvas's top-left corner
};

constexpr u32 kFrameQwords = sizeof(FrameConstants) / 16;

// The qwords a partial update rewrites mid-frame: the view-projection and the GS mapping, before
// the window state the programs keep.
constexpr u32 kViewQwords = offsetof(FrameConstants, window) / 16;

static_assert(sizeof(FrameConstants) == 12 * 16 && kFrameQwords <= kFrameRegionQwords,
              "the frame constants fit their 16 qwords");

static_assert(offsetof(FrameConstants, gs_scale) == 4 * 16 && offsetof(FrameConstants, window) == 7 * 16 &&
                  offsetof(FrameConstants, null_tag) == 8 * 16 && offsetof(FrameConstants, canvas_offset) == 11 * 16,
              "vu_memory.vush's Frame");

} // namespace ember::gfx::vu
