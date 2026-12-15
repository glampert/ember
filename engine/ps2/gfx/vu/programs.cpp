// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: programs.cpp
// Brief: The engine's VU1 programs as linked: the table vu::ProgramManager takes, and the checks
//        that every generated layout is the one layout.hpp describes (vu-microprograms.md: the
//        generated header is the EE/VU contract).
//
// Ported from doom3-bfg-ps2: src/ps2/renderer/vu.{h,cpp} (docs/reuse.md).
// ================================================================================================

#include "ember/engine/ps2/gfx/vu/programs.hpp"

#include "ember/engine/ps2/gfx/gs/device.hpp"
#include "ember/engine/ps2/gfx/vu/program_code.hpp"
#include "ember/engine/ps2/sys/sync.hpp"

#include <array>
#include <cstddef>
#include <type_traits>

#include "vu/canvas_triangles.vusl.hpp"
#include "vu/clipper.vusl.hpp"
#include "vu/passthrough.vusl.hpp"
#include "vu/static_test.vusl.hpp"

namespace ember::gfx::vu
{
namespace
{

namespace canvas = vusl::CanvasTriangles;
namespace clipper = vusl::Clipper;
namespace passthrough = vusl::Passthrough;
namespace static_test = vusl::StaticTest;

// ---- Every program reads one Frame, at one address --------------------------------------------

using Frame = static_test::Frame;

static_assert(std::is_same_v<Frame, passthrough::Frame> && std::is_same_v<Frame, canvas::Frame> &&
                  std::is_same_v<Frame, clipper::Frame>,
              "every program includes one vu_memory.vush");

static_assert(u32(static_test::kFrameAddress) == kFrameAddress && u32(passthrough::kFrameAddress) == kFrameAddress &&
                  u32(canvas::kFrameAddress) == kFrameAddress && u32(clipper::kFrameAddress) == kFrameAddress,
              "every program reads the frame constants at one address");

static_assert(sizeof(Frame) == sizeof(FrameConstants), "vu::FrameConstants is vu_memory.vush's Frame");

static_assert(offsetof(Frame, gs_scale) == offsetof(FrameConstants, gs_scale) &&
                  offsetof(Frame, clip_shrink) == offsetof(FrameConstants, clip_shrink) &&
                  offsetof(Frame, gs_offset) == offsetof(FrameConstants, gs_offset) &&
                  offsetof(Frame, clip_distance) == offsetof(FrameConstants, clip_distance) &&
                  offsetof(Frame, clip_scale) == offsetof(FrameConstants, clip_scale) &&
                  offsetof(Frame, window) == offsetof(FrameConstants, window) &&
                  offsetof(Frame, window_step) == offsetof(FrameConstants, window_step) &&
                  offsetof(Frame, null_tag) == offsetof(FrameConstants, null_tag) &&
                  offsetof(Frame, triangle_tag) == offsetof(FrameConstants, triangle_tag) &&
                  offsetof(Frame, canvas_scale) == offsetof(FrameConstants, canvas_scale) &&
                  offsetof(Frame, canvas_offset) == offsetof(FrameConstants, canvas_offset),
              "vu::FrameConstants matches vu_memory.vush's Frame member for member");

// ---- The double buffer, the windows and the clipper's memory ----------------------------------

static_assert(u32(passthrough::kPacketVifBase) == kInputBase &&
                  u32(passthrough::kPacketVifOffset) == kInputHalfQwords && u32(canvas::kBatchVifBase) == kInputBase &&
                  u32(canvas::kBatchVifOffset) == kInputHalfQwords && u32(static_test::kBatchVifBase) == kInputBase &&
                  u32(static_test::kBatchVifOffset) == kInputHalfQwords,
              "every program reads the one double buffer");

static_assert(u32(static_test::kWindowsAddress) == kWindowsAddress &&
                  sizeof(static_test::Window) / 16 == kWindowQwords &&
                  sizeof(static_test::Windows) / 16 == 2 * kWindowQwords,
              "the output windows are where layout.hpp says");

static_assert(u32(static_test::kScratchAddress) == kScratchAddress && u32(clipper::kClipAddress) == kClipAddress &&
                  u32(static_test::kWorkAddress) == kWorkAddress &&
                  u32(static_test::kWorkAddress) + sizeof(static_test::WorkArea) / 16 <= kInputBase,
              "the work area, the scratch and the clipper's buffers are where layout.hpp says");

static_assert(u32(clipper::kSpillAddress) + sizeof(clipper::ClipSpill) / 16 == kDataMemoryQwords,
              "the clipper's memory ends data memory");

// ---- Batches -----------------------------------------------------------------------------------

static_assert(u32(canvas::kBatchVertices) == kCanvasHeadQwords &&
                  u32(canvas::kBatchVerticesStride) == kCanvasVertexQwords &&
                  sizeof(canvas::Vertex) == kCanvasVertexQwords * 16,
              "CanvasTriangles' batch: two head qwords, then two qwords a vertex");

static_assert(u32(static_test::kBatchVertices) == kStaticHeadQwords &&
                  u32(static_test::kBatchVerticesStride) == kStaticVertexQwords &&
                  sizeof(static_test::Vertex) == sizeof(static_test::Projected),
              "StaticTest's batch: one head qword, then four qwords a vertex, rewritten in place");

// ---- Micro memory ------------------------------------------------------------------------------

static_assert(u32(static_test::kClipperMicroAddress) == u32(clipper::kMicroAddress),
              "StaticTest calls the clipper where it is uploaded");

static_assert(u32(clipper::kMicroAddress) + u32(clipper::kInstructions) <= kMicroMemoryInstructions,
              "the clipper fits micro memory");

static_assert(u32(passthrough::kInstructions) + 1 + u32(canvas::kInstructions) + 1 + u32(static_test::kInstructions) +
                      1 <=
                  u32(clipper::kMicroAddress),
              "the resident programs and StaticTest fit below the clipper");

} // namespace

bool init_programs(ProgramManager& manager)
{
    // In Program order: one entry per Program (the array's size is kProgramCount, and a missing
    // initializer would leave a null name and code that init rejects).
    static_assert(kProgramCount == 3, "a Program was added: give it its entry here");
    const std::array<ProgramCode, kProgramCount> programs = { {
        { program_name(Program::Passthrough), passthrough::code(), Residency::Resident, false },
        { program_name(Program::CanvasTriangles), canvas::code(), Residency::Resident, false },
        { program_name(Program::StaticTest), static_test::code(), Residency::Swappable, true },
    } };
    const ProgramCode clipper_code{ "Clipper", clipper::code(), Residency::Resident, false };

    // The code is REF'd from where it was linked: what the D-cache holds of it must be in memory.
    for (const ProgramCode& program : programs)
    {
        sys::write_back(program.code);
    }
    sys::write_back(clipper_code.code);

    return manager.init(programs, clipper_code, u32(clipper::kMicroAddress));
}

Viewport viewport(const gs::Device& device)
{
    Viewport out;
    out.center_x = static_cast<f32>(device.origin_x() + device.width() / 2);
    out.center_y = static_cast<f32>(device.origin_y() + device.height() / 2);
    out.width = static_cast<f32>(device.width());
    out.height = static_cast<f32>(device.height());

    // ftoi4 writes a signed word: 32-bit depth keeps below 2^31 (2^31 - 128, a whole float).
    out.depth_max = device.mode().depth_format == gs::DepthFormat::Depth32 ? 2147483520.0f : 65535.0f;
    return out;
}

u32 canvas_max_vertices()
{
    return u32(canvas::kBatchMaxCount);
}

u32 static_max_vertices()
{
    return u32(static_test::kBatchMaxCount);
}

} // namespace ember::gfx::vu
