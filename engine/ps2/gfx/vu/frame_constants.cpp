// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: frame_constants.cpp
// Brief: Filling the VU1 frame constants and sending them through the display list.
// ================================================================================================

#include "ember/engine/ps2/gfx/vu/frame_constants.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/ps2/gfx/gs/gif.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"
#include "ember/engine/ps2/gfx/vif/vif.hpp"

#include <cstring>

namespace ember::gfx::vu
{
namespace
{

// Half the GS window's 4096 units: clip / w of +-1 reaches its edges.
constexpr f32 kWindowHalf = 2048.0f;

void store_tag(Qword& out, const gs::GifTag& tag)
{
    out.dw[0] = tag.lo;
    out.dw[1] = tag.hi;
}

} // namespace

void init_frame_constants(FrameConstants& frame)
{
    frame = {};
    frame.view_projection = Mat4::identity();

    frame.gs_scale[0] = kWindowHalf;
    frame.gs_scale[1] = kWindowHalf;
    frame.gs_offset[0] = kWindowHalf;
    frame.gs_offset[1] = kWindowHalf;
    frame.clip_shrink = 1.0f - kClipShrink;
    frame.clip_distance = kClipDistanceScale;
    frame.clip_scale[0] = kGuardBandScale;
    frame.clip_scale[1] = kGuardBandScale;
    frame.clip_scale[2] = 1.0f;

    // Window A first; the programs alternate from there.
    frame.window = static_cast<s32>(kWindowsAddress);
    frame.window_step = static_cast<s32>(kWindowQwords);

    store_tag(frame.null_tag, gs::ad_tag(0, true));
    const u64 triangles = gs::prim({ .type = gs::PrimType::Triangle, .shading = gs::Shading::Gouraud });
    store_tag(frame.triangle_tag,
              gs::gif_tag_with_prim(0, false, gs::GifFlag::Packed,
                                    gs::gif_regs(gs::GifReg::St, gs::GifReg::Rgbaq, gs::GifReg::Xyz2), triangles));

    frame.canvas_scale = { 1.0f, 1.0f, 0.0f, 0.0f };
    frame.canvas_offset = { 0.0f, 0.0f, 0.0f, 0.0f };
}

void set_view_projection(FrameConstants& frame, const Mat4& view_projection, const Viewport& viewport)
{
    EMBER_ASSERT(viewport.width > 0.0f && viewport.height > 0.0f && viewport.depth_max > 0.0f);

    // The screen's share of the window: NDC +-1 becomes +-(width / 2) / 2048 in x, and the same
    // for y (NDC +y is already down, as the GS's y). Row vectors: scaling the columns scales the
    // result's x and y.
    const f32 scale_x = viewport.width * 0.5f / kWindowHalf;
    const f32 scale_y = viewport.height * 0.5f / kWindowHalf;

    frame.view_projection = view_projection;
    for (Vec4& row : frame.view_projection.rows)
    {
        row.x *= scale_x;
        row.y *= scale_y;
    }

    // ftoi4 takes 4 fraction bits: z / w in [-1, 1] lands on [0, depth_max / 16] before it, so the
    // depth written is depth_max at the near plane and 0 at the far one.
    const f32 depth_half = viewport.depth_max / 32.0f;
    frame.gs_scale[0] = kWindowHalf;
    frame.gs_scale[1] = kWindowHalf;
    frame.gs_scale[2] = depth_half;
    frame.gs_offset[0] = viewport.center_x;
    frame.gs_offset[1] = viewport.center_y;
    frame.gs_offset[2] = depth_half;
}

void set_canvas_mapping(FrameConstants& frame, Vec2 scale, Vec2 offset)
{
    frame.canvas_scale = { scale.x, scale.y, 0.0f, 0.0f };
    frame.canvas_offset = { offset.x, offset.y, 0.0f, 0.0f };
}

void write_frame_constants(dma::DisplayList& list, const FrameConstants& frame)
{
    list.flush_e();
    list.vif_codes(vif::base(kInputBase), vif::offset(kInputHalfQwords));

    const std::span<Qword> out = list.unpack(vif::UnpackFormat::V4_32, kFrameQwords, kFrameAddress);
    std::memcpy(out.data(), &frame, sizeof(frame));
}

void write_view_projection(dma::DisplayList& list, const FrameConstants& frame)
{
    list.flush_e();

    const std::span<Qword> out = list.unpack(vif::UnpackFormat::V4_32, kViewQwords, kFrameAddress);
    std::memcpy(out.data(), &frame, kViewQwords * 16);
}

} // namespace ember::gfx::vu
