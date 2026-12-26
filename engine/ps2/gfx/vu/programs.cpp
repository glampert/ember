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
#include "ember/engine/ps2/gfx/vu/displace.hpp"
#include "ember/engine/ps2/gfx/vu/program_code.hpp"
#include "ember/engine/ps2/gfx/vu/static_lit.hpp"
#include "ember/engine/ps2/sys/sync.hpp"

#include <array>
#include <cstddef>
#include <type_traits>

#include "vu/canvas_triangles.vusl.hpp"
#include "vu/clipper.vusl.hpp"
#include "vu/displace.vusl.hpp"
#include "vu/passthrough.vusl.hpp"
#include "vu/static_lit.vusl.hpp"

namespace ember::gfx::vu
{
namespace
{

namespace canvas = vusl::CanvasTriangles;
namespace clipper = vusl::Clipper;
namespace displace = vusl::Displace;
namespace passthrough = vusl::Passthrough;
namespace static_lit = vusl::StaticLit;

// ---- Every program reads one Frame, at one address --------------------------------------------

using Frame = static_lit::Frame;

static_assert(std::is_same_v<Frame, passthrough::Frame> && std::is_same_v<Frame, canvas::Frame> &&
                  std::is_same_v<Frame, clipper::Frame> && std::is_same_v<Frame, displace::Frame>,
              "every program includes one vu_memory.vush");

static_assert(u32(static_lit::kFrameAddress) == kFrameAddress && u32(passthrough::kFrameAddress) == kFrameAddress &&
                  u32(canvas::kFrameAddress) == kFrameAddress && u32(clipper::kFrameAddress) == kFrameAddress &&
                  u32(displace::kFrameAddress) == kFrameAddress,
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
                  offsetof(Frame, window_tag) == offsetof(FrameConstants, window_tag) &&
                  offsetof(Frame, canvas_scale) == offsetof(FrameConstants, canvas_scale) &&
                  offsetof(Frame, canvas_offset) == offsetof(FrameConstants, canvas_offset),
              "vu::FrameConstants matches vu_memory.vush's Frame member for member");

// ---- The double buffer, the windows and the clipper's memory ----------------------------------

static_assert(u32(passthrough::kPacketVifBase) == kInputBase &&
                  u32(passthrough::kPacketVifOffset) == kInputHalfQwords && u32(canvas::kBatchVifBase) == kInputBase &&
                  u32(canvas::kBatchVifOffset) == kInputHalfQwords && u32(static_lit::kBatchVifBase) == kInputBase &&
                  u32(static_lit::kBatchVifOffset) == kInputHalfQwords && u32(displace::kBatchVifBase) == kInputBase &&
                  u32(displace::kBatchVifOffset) == kInputHalfQwords,
              "every program reads the one double buffer");

static_assert(u32(static_lit::kWindowsAddress) == kWindowsAddress && sizeof(static_lit::Window) / 16 == kWindowQwords &&
                  sizeof(static_lit::Windows) / 16 == 2 * kWindowQwords &&
                  u32(displace::kWindowsAddress) == kWindowsAddress,
              "the output windows are where layout.hpp says");

static_assert(u32(displace::kWorkAddress) == kWorkAddress &&
                  u32(displace::kWorkAddress) + sizeof(displace::WorkArea) / 16 <= kInputBase,
              "Displace's work area is where layout.hpp says");

static_assert(u32(clipper::kClipAddress) == kClipAddress && u32(static_lit::kWorkAddress) == kWorkAddress &&
                  u32(static_lit::kWorkAddress) + sizeof(static_lit::WorkArea) / 16 <= kInputBase,
              "the work area and the clipper's buffers are where layout.hpp says");

static_assert(u32(clipper::kSpillAddress) + sizeof(clipper::ClipSpill) / 16 == kDataMemoryQwords,
              "the clipper's memory ends data memory");

// ---- Batches -----------------------------------------------------------------------------------

static_assert(u32(canvas::kBatchVertices) == kCanvasHeadQwords &&
                  u32(canvas::kBatchVerticesStride) == kCanvasVertexQwords &&
                  sizeof(canvas::Vertex) == kCanvasVertexQwords * 16,
              "CanvasTriangles' batch: two head qwords, then two qwords a vertex");

static_assert(sizeof(static_lit::Draw) == sizeof(StaticLitDraw) &&
                  offsetof(static_lit::Draw, up) == offsetof(StaticLitDraw, up) &&
                  offsetof(static_lit::Draw, ground) == offsetof(StaticLitDraw, ground) &&
                  offsetof(static_lit::Draw, sky_delta) == offsetof(StaticLitDraw, sky_delta) &&
                  offsetof(static_lit::Draw, to_light) == offsetof(StaticLitDraw, to_light) &&
                  offsetof(static_lit::Draw, directional) == offsetof(StaticLitDraw, directional) &&
                  offsetof(static_lit::Draw, points) == offsetof(StaticLitDraw, points) &&
                  offsetof(static_lit::Draw, material) == offsetof(StaticLitDraw, material) &&
                  offsetof(static_lit::Draw, pass_count) == offsetof(StaticLitDraw, pass_count) &&
                  offsetof(static_lit::Draw, passes) == offsetof(StaticLitDraw, passes) &&
                  sizeof(static_lit::PointLight) == sizeof(StaticLitPointLight) &&
                  sizeof(static_lit::PassState) == sizeof(StaticLitPass),
              "vu::StaticLitDraw matches static_lit.vusl's Draw member for member");

static_assert(offsetof(static_lit::Batch, count) == kStaticLitDrawQwords * 16 + 12 &&
                  u32(static_lit::kBatchVertices) == kStaticLitDrawQwords + kStaticLitCountQwords &&
                  u32(static_lit::kBatchVerticesStride) == kStaticLitVertexQwords &&
                  sizeof(static_lit::Vertex) == sizeof(StaticLitVertex) &&
                  sizeof(static_lit::Vertex) == sizeof(static_lit::Projected),
              "StaticLit's batch: the draw, the count, then four qwords a vertex, rewritten in place");

static_assert(kStaticLitBatchVertices <= u32(static_lit::kBatchMaxCount),
              "a StaticLit batch fits the double-buffer half");

static_assert(std::is_same_v<static_lit::Draw, displace::Draw>,
              "Displace's draw header is StaticLit's (lit_draw.vush)");

static_assert(sizeof(displace::Shape) == sizeof(DisplaceShape) &&
                  offsetof(displace::Shape, slope_u) == offsetof(DisplaceShape, slope_u) &&
                  offsetof(displace::Shape, slope_v) == offsetof(DisplaceShape, slope_v) &&
                  offsetof(displace::Shape, normal) == offsetof(DisplaceShape, normal) &&
                  offsetof(displace::Shape, step_u) == offsetof(DisplaceShape, step_u) &&
                  offsetof(displace::Shape, step_v) == offsetof(DisplaceShape, step_v) &&
                  offsetof(displace::Shape, st_step_u) == offsetof(DisplaceShape, st_step_u) &&
                  offsetof(displace::Shape, st_step_v) == offsetof(DisplaceShape, st_step_v),
              "vu::DisplaceShape matches displace.vusl's Shape member for member");

static_assert(offsetof(displace::Batch, shape) == offsetof(DisplaceHead, shape) &&
                  offsetof(displace::Batch, origin) == offsetof(DisplaceHead, patch) &&
                  offsetof(displace::Batch, list) == offsetof(DisplaceHead, patch) + offsetof(DisplacePatch, list) &&
                  offsetof(displace::Batch, st) == offsetof(DisplaceHead, patch) + offsetof(DisplacePatch, st) &&
                  offsetof(displace::Batch, side) == offsetof(DisplaceHead, patch) + offsetof(DisplacePatch, side) &&
                  offsetof(displace::Batch, count) == offsetof(DisplaceHead, patch) + offsetof(DisplacePatch, count) &&
                  u32(displace::kBatchPoints) == kDisplaceHeadQwords && u32(displace::kBatchPointsStride) == 1 &&
                  u32(displace::kBatchRowsStride) == kDisplaceProjectedQwords &&
                  sizeof(displace::Shaped) == sizeof(displace::Projected) &&
                  u32(displace::BatchRows(1)) == kDisplaceHeadQwords + 1,
              "Displace's batch: the head, a qword a point, then four qwords a projected point");

// ---- Micro memory ------------------------------------------------------------------------------

static_assert(u32(static_lit::kClipperMicroAddress) == u32(clipper::kMicroAddress) &&
                  u32(displace::kClipperMicroAddress) == u32(clipper::kMicroAddress),
              "StaticLit and Displace call the clipper where it is uploaded");

static_assert(u32(clipper::kMicroAddress) + u32(clipper::kInstructions) <= kMicroMemoryInstructions,
              "the clipper fits micro memory");

static_assert(u32(passthrough::kInstructions) + 1 + u32(canvas::kInstructions) + 1 + u32(static_lit::kInstructions) +
                      1 + u32(displace::kInstructions) + 1 <=
                  u32(clipper::kMicroAddress),
              "the resident programs, StaticLit and Displace fit below the clipper together: a frame of both "
              "swaps neither");

} // namespace

bool init_programs(ProgramManager& manager)
{
    // In Program order: one entry per Program (the array's size is kProgramCount, and a missing
    // initializer would leave a null name and code that init rejects).
    static_assert(kProgramCount == 4, "a Program was added: give it its entry here");
    const std::array<ProgramCode, kProgramCount> programs = { {
        { program_name(Program::Passthrough), passthrough::code(), Residency::Resident, false },
        { program_name(Program::CanvasTriangles), canvas::code(), Residency::Resident, false },
        { program_name(Program::StaticLit), static_lit::code(), Residency::Swappable, true },
        { program_name(Program::Displace), displace::code(), Residency::Swappable, true },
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

} // namespace ember::gfx::vu
