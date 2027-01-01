// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: backend.cpp
// Brief: renderer::Backend on PS2, on gfx::gs::Device, the GIF/VIF/DMA encoders and VU1.
//
// Each frame is one VIF1 chain built by the display list (dma::Frames, rendering.md §1.2): a
// DIRECT block with the drawing environment and the clear, the VU1 frame constants (with the
// canvas mapping), then the canvas triangles in batches (canvas_triangles.vusl), each unpacked
// inline as CNT payload into the double-buffer half VIF1 is filling and run by an MSCAL that maps
// them to the GS window and XGKICKs them, so VIF1 fills one half while VU1 runs the other; the
// chain ends with FLUSH and FINISH. vu::ProgramManager uploads the programs a frame binds
// (rendering.md §1.4).
//
// Pipelined (the default, D-58): the EE builds frame N+1 while VIF1, VU1 and the GS draw frame N.
// Frame N+1's kick waits for N's FINISH, shows N at the next vsync (asleep on the VBLANK_S
// semaphore, system.md §1.1), then sends N+1, which draws into the buffer N's flip took off the
// screen. Serial frames (Config::pipelined_frames false, --serial-frames), a frame with a capture,
// and every restart wait for the chain and show it at once. Every wait on the graphics path gives
// up after about a second with EMBER_ENABLE_GPU_DUMP and dumps it (engine/debug/gpu.hpp, D-52).
//
// Init brings the GS up in the configured mode and draws the boot splash into the buffer on
// screen, which stays until the first frame presents (renderer/splash.hpp, D-56).
//
// Derived from oxide-vcl: samples/hello_triangle/main.cpp (MIT OR Apache-2.0).
// ================================================================================================

#include "ember/engine/renderer/backend.hpp"
#include "ember/engine/ps2/renderer/backend.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/debug/gpu.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/math/matrix.hpp"
#include "ember/engine/profile/frame_log.hpp"
#include "ember/engine/profile/frame_profiler.hpp"
#include "ember/engine/ps2/gfx/dma/channel.hpp"
#include "ember/engine/ps2/gfx/dma/frames.hpp"
#include "ember/engine/ps2/gfx/gs/device.hpp"
#include "ember/engine/ps2/gfx/gs/gif.hpp"
#include "ember/engine/ps2/gfx/gs/texture_layout.hpp"
#include "ember/engine/ps2/gfx/vif/vif.hpp"
#include "ember/engine/ps2/gfx/vram/texture_cache.hpp"
#include "ember/engine/ps2/gfx/vu/displace.hpp"
#include "ember/engine/ps2/gfx/vu/layout.hpp"
#include "ember/engine/ps2/gfx/vu/program_code.hpp"
#include "ember/engine/ps2/gfx/vu/programs.hpp"
#include "ember/engine/ps2/gfx/vu/static_lit.hpp"
#include "ember/engine/ps2/sys/sync.hpp"
#include "ember/engine/renderer/batching.hpp"
#include "ember/engine/renderer/displacement.hpp"
#include "ember/engine/renderer/lighting.hpp"
#include "ember/engine/renderer/splash.hpp"
#include "ember/engine/renderer/texture_lod.hpp"
#include "ember/engine/time/time.hpp"

#include "splash/ember.splash.hpp"

#include <cstddef>
#include <cstring>

namespace ember::renderer
{
namespace
{

using namespace detail; // backend.hpp's constants, resources and state

// ------------------------------------------------------------------------------------------------
// Backend state

static BackendState s_state;

// ------------------------------------------------------------------------------------------------
// Display modes

gs::DisplayMode to_gs_mode(const DisplayConfig& display)
{
    gs::DisplayMode mode;
    mode.output = display.output == VideoOutput::Progressive480   ? gs::Output::Progressive480
                  : display.output == VideoOutput::Progressive720 ? gs::Output::Progressive720
                  : display.output == VideoOutput::Interlaced1080 ? gs::Output::Interlaced1080
                                                                  : gs::Output::Interlaced;
    mode.standard = display.standard == VideoStandard::Ntsc  ? gs::Standard::Ntsc
                    : display.standard == VideoStandard::Pal ? gs::Standard::Pal
                                                             : gs::Standard::Auto;
    mode.interlace = display.interlace == Interlace::Frame ? gs::Interlace::Frame : gs::Interlace::Field;
    mode.frame_format = display.frame_format == FrameFormat::Color16            ? gs::FrameFormat::Color16
                        : display.frame_format == FrameFormat::Color32Display16 ? gs::FrameFormat::Color32Display16
                                                                                : gs::FrameFormat::Color32;
    mode.depth_format = display.depth_format == DepthFormat::Depth32 ? gs::DepthFormat::Depth32
                        : display.depth_format == DepthFormat::None  ? gs::DepthFormat::None
                                                                     : gs::DepthFormat::Depth16;
    return mode;
}

// ------------------------------------------------------------------------------------------------
// Chains

// The frame drawn last, if it waits to be shown: the before-send action of the next kick.
void show_pending(void* /*user*/)
{
    if (s_state.show_pending)
    {
        EMBER_ASSERT_MSG(s_state.frames.fence_done(s_state.show_fence), "a frame shown before its chain (%u) finished",
                         s_state.show_fence);
        s_state.show_pending = false;
        s_state.device.show(s_state.show_buffer);
    }
}

// Everything sent has drawn, and the frame waiting for its present is on screen: before a
// restart, a capture, a serial frame's end and shutdown.
void drain_frames()
{
    s_state.frames.wait_idle();
    s_state.frames.set_before_send(nullptr, nullptr);
    show_pending(nullptr);
}

// The frame constants for the device's mode: canvas pixels to the GS window (the canvas's top-left
// corner is the buffer's, both y axes grow down, and a FRAME mode buffer holds every other line of
// the picture), and the 3D mapping of its draw buffers.
void init_frame_mapping(const gs::Device& device, u32 canvas_height)
{
    vu::FrameConstants& frame = s_state.frame_constants;
    vu::init_frame_constants(frame);

    const f32 y_scale = static_cast<f32>(device.height()) / static_cast<f32>(canvas_height);
    vu::set_canvas_mapping(frame, { 1.0f, y_scale },
                           { static_cast<f32>(device.origin_x()), static_cast<f32>(device.origin_y()) });
    s_state.canvas_scale_y = y_scale;
    s_state.canvas_width = static_cast<f32>(device.width());
    s_state.canvas_height = static_cast<f32>(canvas_height);
    s_state.origin_x = static_cast<f32>(device.origin_x());
    s_state.origin_y = static_cast<f32>(device.origin_y());
    vu::set_view_projection(frame, Mat4::identity(), vu::viewport(device));

    // Gouraud-shaded, alpha-blended triangles: one GIF tag per batch, RGBAQ + XYZ2 per vertex. The
    // VU program copies the tag into its output packet; NLOOP is set per batch.
    const u64 prim = gs::prim({ .type = gs::PrimType::Triangle, .shading = gs::Shading::Gouraud, .blend = true });
    const gs::GifTag tag =
        gs::gif_tag_with_prim(0, true, gs::GifFlag::Packed, gs::gif_regs(gs::GifReg::Rgbaq, gs::GifReg::Xyz2), prim);
    s_state.batch_head.tag.dw[0] = tag.lo;
    s_state.batch_head.tag.dw[1] = tag.hi;
}

// The picture's lines: the canvas's coordinate space.
u32 canvas_height(const gs::Device& device)
{
    return gs::visible_lines(device.mode());
}

// ------------------------------------------------------------------------------------------------
// Frames

// The drawing environment and the clear, then the VU1 frame constants: the chain's first
// commands, so the DIRECT block is ordered (nothing runs before it).
void begin_gs_frame(dma::DisplayList& list, Color clear_color)
{
    gs::GifWriter writer = list.begin_direct(kFrameStateQwords);
    writer.begin_ad();
    s_state.device.write_frame_state(writer, gs::Target::Draw);
    s_state.device.write_clear(writer, clear_color);
    writer.end_ad();
    list.end_direct(writer);

    vu::write_frame_constants(list, s_state.frame_constants);
}

// One batch, written straight into the chain as one UNPACK into the double-buffer half VIF1 is
// filling (TOPS), then MSCAL runs CanvasTriangles on it at `entry`. No FLUSH: VIF1 fills the
// other half while VU1 runs this one, and the program's null-tag kick keeps its packet from
// being overwritten under the GIF.
void draw_batch(dma::DisplayList& list, u32 entry, const CanvasVertex* vertices, u32 count)
{
    EMBER_ASSERT(count > 0 && count <= kMaxBatchVertices && count % 3 == 0);

    s_state.batch_head.count = static_cast<vusl::int16_lane>(count);
    s_state.batch_head.tag.dw[0] = (s_state.batch_head.tag.dw[0] & ~u64{ 0x7FFF }) | count; // NLOOP

    const u32 head_qwords = static_cast<u32>(canvas::kBatchVertices);
    const u32 batch_qwords = head_qwords + count * static_cast<u32>(canvas::kBatchVerticesStride);
    const std::span<Qword> out =
        list.unpack(vif::UnpackFormat::V4_32, batch_qwords, 0, vif::kNop, vif::UnpackAddress::AddTops);

    std::memcpy(out.data(), &s_state.batch_head, sizeof(s_state.batch_head));

    // Two qwords a vertex: its colour, then its position.
    Qword* q = out.data() + head_qwords;
    for (u32 i = 0; i < count; ++i, q += 2)
    {
        const CanvasVertex& in = vertices[i];
        const f32 vertex[8] = { static_cast<f32>(in.color.r),
                                static_cast<f32>(in.color.g),
                                static_cast<f32>(in.color.b),
                                static_cast<f32>(in.color.a),
                                in.position.x,
                                in.position.y,
                                0.0f,
                                0.0f };
        std::memcpy(q, vertex, sizeof(vertex));
    }

    list.mscal(entry);
}

// ------------------------------------------------------------------------------------------------
// Textures and palettes

// Whether `layout` leaves room for the CLUT slots above its buffers (an HD mode leaves 32 pages).
bool palettes_fit(const gs::VramLayout& layout)
{
    const u32 clut_blocks = s_state.palette_live.size() * kClutBlocks;
    return layout.texture_begin_block + clut_blocks <= layout.texture_end_block;
}

// VRAM for the device's mode: the CLUT slots at the top of the texture range, the cache's arena
// below them. Nothing is resident afterwards, and every palette uploads again.
void reset_texture_vram(const gs::Device& device)
{
    const gs::VramLayout& layout = device.layout();
    EMBER_VERIFY_MSG(palettes_fit(layout), "renderer: %u palettes' CLUT slots do not fit the mode's VRAM",
                     s_state.palette_live.size());

    const u32 clut_blocks = s_state.palette_live.size() * kClutBlocks;
    s_state.clut_base = layout.texture_end_block - clut_blocks;
    s_state.cache.reset(layout.texture_begin_block, s_state.clut_base);
    s_state.texture_stats = {};
    s_state.texture_stats.vram = true;
    s_state.texture_stats.buffers_kib = layout.fixed_pages * 8;
    s_state.texture_stats.arena_kib = (s_state.clut_base - layout.texture_begin_block) / 4;
    log::info(log::Channel::Renderer, "Texture VRAM: %u KiB for textures, %u palette slots",
              s_state.texture_stats.arena_kib, s_state.palette_live.size());

    for (u8& dirty : s_state.palette_dirty)
    {
        dirty = 1;
    }
}

u32 clut_block(u32 palette)
{
    return s_state.clut_base + palette * kClutBlocks;
}

// The changed palettes' CLUTs into VRAM, at the chain's start: chain N has finished before chain
// N + 1's uploads run, so no draw in flight reads them.
void upload_palettes(dma::DisplayList& list)
{
    for (u32 palette = 0; palette < s_state.palette_live.size(); ++palette)
    {
        if (s_state.palette_live[palette] == 0 || s_state.palette_dirty[palette] == 0)
        {
            continue;
        }
        s_state.palette_dirty[palette] = 0;

        constexpr u32 kQwords = 6 + kClutQwords;
        gs::GifWriter writer{ list.cnt(kQwords, vif::kNop, vif::direct(kQwords)) };
        writer.begin_ad();
        writer.set(gs::Reg::BitBltBuf, gs::bitbltbuf(0, 0, gs::Psm::Ct32, clut_block(palette), 1, gs::Psm::Ct32));
        writer.set(gs::Reg::TrxPos, gs::trxpos(0, 0, 0, 0));
        writer.set(gs::Reg::TrxReg, gs::trxreg(16, 16));
        writer.set(gs::Reg::TrxDir, gs::trxdir(gs::TransferDir::HostToLocal));
        writer.end_ad();
        writer.tag(gs::image_tag(kClutQwords, false));
        const std::span<Qword> data = writer.reserve(kClutQwords);
        std::memcpy(data.data(), &s_state.cluts[palette * kClutQwords], kClutQwords * 16);
        writer.finish();
    }
}

// ------------------------------------------------------------------------------------------------
// Sprites: A+D packets through Passthrough, so they stay ordered with the triangle batches on PATH1

// Consecutive sprites gather into one packet: an A+D tag, then up to 9 registers a sprite. One
// UNPACK carries it, so at most 256 qwords (it also fits a double-buffer half).
constexpr u32 kSpritePacketQwords = vif::kMaxUnpackVectors;
static_assert(kSpritePacketQwords <= vu::kInputHalfQwords, "a sprite packet fits a double-buffer half");
constexpr u32 kSpriteRegisters = 11; // PRIM, TEX0, MIPTBP1-2, TEX1, CLAMP, RGBAQ, 2 x (UV, XYZ2)

alignas(16) static Qword s_sprite_packet[kSpritePacketQwords];

struct SpriteBatch
{
    u32 registers = 0; // A+D qwords after the tag
    u32 entry = 0;     // Passthrough's MSCAL address, once bound this frame
    bool bound = false;

    // The state the packet set last: a sprite that needs the same skips them (a run of glyphs
    // costs 5 registers each, not 9, and an indexed TEX0 is not sent again, so its CLUT is not
    // reloaded either). Forgotten at each flush, as the packet ends.
    bool state_set = false;
    u64 tex0 = 0;
    u64 tex1 = 0;
    u64 clamp = 0;
    u64 prim = 0;
};

void flush_sprites(dma::DisplayList& list, SpriteBatch& batch)
{
    if (batch.registers == 0)
    {
        return;
    }
    if (!batch.bound)
    {
        batch.entry = s_state.programs.bind(list, vu::Program::Passthrough);
        batch.bound = true;
    }

    const gs::GifTag tag = gs::ad_tag(batch.registers, true);
    s_sprite_packet[0].dw[0] = tag.lo;
    s_sprite_packet[0].dw[1] = tag.hi;

    const u32 qwords = 1 + batch.registers;
    const std::span<Qword> out =
        list.unpack(vif::UnpackFormat::V4_32, qwords, 0, vif::kNop, vif::UnpackAddress::AddTops);
    std::memcpy(out.data(), s_sprite_packet, qwords * 16);
    list.mscal(batch.entry);
    batch.registers = 0;
    batch.state_set = false;
    batch.tex0 = 0;
}

void put(SpriteBatch& batch, gs::Reg reg, u64 value)
{
    Qword& q = s_sprite_packet[1 + batch.registers++];
    q.dw[0] = value;
    q.dw[1] = static_cast<u64>(reg);
}

// Canvas pixels to 12.4 window coordinates, rounded.
u32 window_x(f32 x)
{
    const f32 window = (s_state.origin_x + x) * 16.0f + 0.5f;
    return window <= 0.0f ? 0 : static_cast<u32>(window);
}

u32 window_y(f32 y)
{
    const f32 window = (s_state.origin_y + y * s_state.canvas_scale_y) * 16.0f + 0.5f;
    return window <= 0.0f ? 0 : static_cast<u32>(window);
}

// Texels to 12.4 UV at the texel's centre (texel centres sit at +0.5, pixel centres at integers).
u32 texel_uv(f32 texels)
{
    const f32 uv = texels * 16.0f + 8.0f;
    return uv <= 0.0f ? 0 : static_cast<u32>(uv);
}

gs::Psm to_psm(TextureFormat format)
{
    switch (format)
    {
    case TextureFormat::Indexed8: return gs::Psm::T8;
    case TextureFormat::Indexed4: return gs::Psm::T4;
    case TextureFormat::Rgba5551: return gs::Psm::Ct16; // TEXA (device init): A 0 -> 0, A 1 -> 0x80
    case TextureFormat::Rgba32: break;
    }
    return gs::Psm::Ct32;
}

gs::Wrap to_wrap(TextureAddress address)
{
    return address == TextureAddress::Repeat ? gs::Wrap::Repeat : gs::Wrap::Clamp;
}

// A resident texture's TEX0 (CLD=1 for an indexed one, D-60), TEX1 and CLAMP.
struct TextureRegisters
{
    u64 tex0 = 0;
    u64 tex1 = 0;
    u64 miptbp1 = 0; // when `mipmapped`
    u64 miptbp2 = 0;
    u64 clamp = 0;
    bool mipmapped = false; // TEX1 samples levels past 0: MIPTBP1/2 must be set with TEX0
};

// How a draw samples its texture: the filter, the address modes, and between mip levels (MipFilter
// None, or a texture of one level, leaves TEX1 as a texture without mips has it: MXL 0, K 0).
struct Sampling
{
    TextureFilter filter = TextureFilter::Nearest;
    TextureAddress address_u = TextureAddress::Clamp;
    TextureAddress address_v = TextureAddress::Clamp;
    MipFilter mip_filter = MipFilter::None;
    u32 levels = 1;
    s32 k = 0; // TEX1's K, 7.4 (texture_lod.hpp)
};

// TEX1: per-pixel LOD (LCM 0, L 0), MMAG the filter, MMIN the filter and the mip filter, MXL the
// last level.
u64 texture_tex1(const Sampling& sampling)
{
    const bool bilinear = sampling.filter == TextureFilter::Bilinear;
    gs::Tex1 tex1;
    tex1.mag = bilinear ? gs::MagFilter::Linear : gs::MagFilter::Nearest;
    tex1.min = bilinear ? gs::MinFilter::Linear : gs::MinFilter::Nearest;

    if (sampling.levels > 1 && sampling.mip_filter != MipFilter::None)
    {
        const bool between = sampling.mip_filter == MipFilter::Linear;
        tex1.min = bilinear ? (between ? gs::MinFilter::LinearMipLinear : gs::MinFilter::LinearMipNearest)
                            : (between ? gs::MinFilter::NearestMipLinear : gs::MinFilter::NearestMipNearest);
        tex1.max_level = sampling.levels - 1;
        tex1.k = sampling.k;
    }
    return gs::tex1(tex1);
}

TextureRegisters texture_registers(u32 index, u32 palette, vram::Placement at, const Sampling& sampling,
                                   gs::TexFunction function)
{
    const Texture& texture = s_state.textures[index];
    gs::Tex0 tex0;
    tex0.block = at.block;
    tex0.width_64 = texture.image.buffer_width;
    tex0.psm = texture.image.psm;
    tex0.width_log2 = texture.width_log2;
    tex0.height_log2 = texture.height_log2;
    tex0.rgba = true;
    tex0.function = function;
    if (texture.indexed)
    {
        // A PSMT4 texture reads the CLUT's first 16 entries: CSM1's first 8 x 2 of the slot.
        tex0.clut_block = clut_block(palette);
        tex0.clut_psm = gs::Psm::Ct32;
        tex0.clut_load = gs::ClutLoad::Load; // CLD=1 on every indexed TEX0 (D-60)
    }

    TextureRegisters out{ gs::tex0(tex0),
                          texture_tex1(sampling),
                          0,
                          0,
                          gs::clamp(to_wrap(sampling.address_u), to_wrap(sampling.address_v)),
                          sampling.levels > 1 && sampling.mip_filter != MipFilter::None };

    // A cooked texture's levels relocate with it: each lies `level_block` past its placement.
    if (out.mipmapped)
    {
        u32 blocks[6] = {};
        u32 widths[6] = { 1, 1, 1, 1, 1, 1 };
        for (u32 l = 1; l < texture.levels; ++l)
        {
            blocks[l - 1] = at.block + texture.level_block[l];
            widths[l - 1] = texture.level_width_64[l];
        }
        out.miptbp1 = gs::miptbp({ blocks[0], blocks[1], blocks[2] }, { widths[0], widths[1], widths[2] });
        out.miptbp2 = gs::miptbp({ blocks[3], blocks[4], blocks[5] }, { widths[3], widths[4], widths[5] });
    }
    return out;
}

// A sprite cut to the canvas (the window's 12.4 registers hold only 4096 pixels): false when none
// of it shows, so it is neither planned nor drawn and the texture cache's binds keep the plan's order.
bool clip_to_canvas(DrawSprite& sprite)
{
    return clip_sprite(sprite.dst, sprite.uv, s_state.canvas_width, s_state.canvas_height);
}

void draw_sprite(dma::DisplayList& list, SpriteBatch& batch, const DrawSprite& drawn)
{
    DrawSprite sprite = drawn;
    if (!clip_to_canvas(sprite))
    {
        return;
    }

    // A texture the cache must upload first goes after the sprites gathered so far.
    const bool textured = sprite.texture != kNoTexture;
    if (textured && !s_state.cache.resident(sprite.texture))
    {
        flush_sprites(list, batch);
    }

    vram::Placement at;
    if (textured)
    {
        at = s_state.cache.bind(list, sprite.texture);
    }

    if (batch.registers + kSpriteRegisters > kSpritePacketQwords - 1)
    {
        flush_sprites(list, batch);
    }

    // A rect's colour is drawn as it is; a textured sprite's modulates, where the GS takes RGB 0x80
    // as 1.0: 255 becomes 0x80, so Color::opaque(255, 255, 255) leaves the texels as they are.
    // Alpha is native already (0x80 = 1.0).
    const auto modulating = [](u8 value)
    {
        return static_cast<u8>((value * 128u + 127u) / 255u);
    };
    const Color color = sprite.color;
    const u64 rgbaq = at.resident ? gs::rgbaq(modulating(color.r), modulating(color.g), modulating(color.b), color.a)
                                  : gs::rgbaq(color.r, color.g, color.b, color.a);
    const u32 x0 = window_x(sprite.dst.x);
    const u32 y0 = window_y(sprite.dst.y);
    const u32 x1 = window_x(sprite.dst.x + sprite.dst.width);
    const u32 y1 = window_y(sprite.dst.y + sprite.dst.height);

    if (!at.resident)
    {
        const u64 prim = gs::prim({ .type = gs::PrimType::Sprite, .blend = true });
        if (!batch.state_set || batch.prim != prim)
        {
            put(batch, gs::Reg::Prim, prim);
            batch.prim = prim;
            batch.state_set = true; // TEX0 and the rest are left as they were: untextured ignores them
        }
        put(batch, gs::Reg::Rgbaq, rgbaq);
        put(batch, gs::Reg::Xyz2, gs::xyz(x0, y0, 0));
        put(batch, gs::Reg::Xyz2, gs::xyz(x1, y1, 0));
        return;
    }

    // A mipmapped sprite's level: its texels a pixel of the draw buffer (Q = 1, so LOD = K).
    Sampling sampling{ sprite.filter, sprite.address_u, sprite.address_v, sprite.mip_filter, sprite.levels, 0 };
    if (sprite.levels > 1 && sprite.mip_filter != MipFilter::None)
    {
        sampling.k = sprite_lod_k(sprite.uv, sprite.dst.width, sprite.dst.height * s_state.canvas_scale_y);
    }
    const TextureRegisters texture =
        texture_registers(sprite.texture, sprite.palette, at, sampling, gs::TexFunction::Modulate);
    const u64 tex0_value = texture.tex0;
    const u64 tex1_value = texture.tex1;
    const u64 clamp_value = texture.clamp;
    const u64 prim_value =
        gs::prim({ .type = gs::PrimType::Sprite, .textured = true, .blend = true, .coords = gs::TexCoords::Uv });

    // An untextured sprite before it set PRIM only: TEX0 and the rest are unknown to the packet.
    const bool known = batch.state_set && batch.tex0 != 0;
    if (!known || batch.tex0 != tex0_value)
    {
        put(batch, gs::Reg::Tex0, tex0_value);
        batch.tex0 = tex0_value;

        // The same TEX0 is the same texture at the same place: its levels are where they were.
        if (texture.mipmapped)
        {
            put(batch, gs::Reg::MipTbp1, texture.miptbp1);
            put(batch, gs::Reg::MipTbp2, texture.miptbp2);
        }
    }
    if (!known || batch.tex1 != tex1_value)
    {
        put(batch, gs::Reg::Tex1, tex1_value);
        batch.tex1 = tex1_value;
    }
    if (!known || batch.clamp != clamp_value)
    {
        put(batch, gs::Reg::Clamp, clamp_value);
        batch.clamp = clamp_value;
    }
    if (!batch.state_set || batch.prim != prim_value)
    {
        put(batch, gs::Reg::Prim, prim_value);
        batch.prim = prim_value;
    }
    batch.state_set = true;
    put(batch, gs::Reg::Rgbaq, rgbaq);
    put(batch, gs::Reg::Uv, gs::uv(texel_uv(sprite.uv.x), texel_uv(sprite.uv.y)));
    put(batch, gs::Reg::Xyz2, gs::xyz(x0, y0, 0));
    put(batch, gs::Reg::Uv, gs::uv(texel_uv(sprite.uv.x + sprite.uv.width), texel_uv(sprite.uv.y + sprite.uv.height)));
    put(batch, gs::Reg::Xyz2, gs::xyz(x1, y1, 0));
}

u32 draw_textures(const DrawMesh& draw, u32 (&out)[kMaxMaterialPasses]);

// The frame's textures, planned in the order its draws and sprites use them, then committed.
void plan_textures(dma::DisplayList& list, const FrameData& frame)
{
    vram::TextureCache& cache = s_state.cache;
    cache.begin_frame();
    for (const DrawMesh& draw : frame.draws)
    {
        u32 textures[kMaxMaterialPasses];
        const u32 count = draw_textures(draw, textures);
        for (u32 i = 0; i < count; ++i)
        {
            cache.plan_use(textures[i]);
        }
    }
    for (const CanvasCommand& command : frame.commands)
    {
        if (command.type != CanvasCommandType::Sprites)
        {
            continue;
        }
        for (u32 i = command.first; i < command.first + command.count; ++i)
        {
            DrawSprite sprite = frame.sprites[i];
            if (sprite.texture != kNoTexture && clip_to_canvas(sprite))
            {
                cache.plan_use(frame.sprites[i].texture);
            }
        }
    }
    cache.commit(list);
}

// ------------------------------------------------------------------------------------------------
// The boot splash

// A PSMT8 page is 128 x 64 texels: 512 x 192 takes 4 x 3 pages, then the CLUT's 4 blocks.
constexpr u32 kSplashBlocks = (kSplashWidth / 128) * ((kSplashHeight + 63) / 64) * gs::kBlocksPerPage;

void draw_splash(const SplashImage& splash)
{
    gs::Device& device = s_state.device;
    const u32 texture_block = device.layout().texture_begin_block;
    const u32 clut_block = texture_block + kSplashBlocks;

    const std::span<const Qword> indices{ static_cast<const Qword*>(static_cast<const void*>(splash.indices)),
                                          kSplashWidth * kSplashHeight / 16 };
    const std::span<const Qword> palette{ static_cast<const Qword*>(static_cast<const void*>(splash.palette)),
                                          256 * 4 / 16 };
    device.upload_image(indices, texture_block, kSplashWidth / 64, gs::Psm::T8, kSplashWidth, kSplashHeight);
    device.upload_image(palette, clut_block, 1, gs::Psm::Ct32, 16, 16);

    // Centred, 1:1 across; a FRAME mode buffer holds every other line, so the sprite is half as tall.
    const u32 height = kSplashHeight * device.height() / canvas_height(device);
    const u32 x0 = device.origin_x() + (device.width() - kSplashWidth) / 2;
    const u32 y0 = device.origin_y() + (device.height() - height) / 2;

    // The PATH3 packet that draws the splash.
    alignas(64) static Qword s_packet[48];

    gs::GifWriter writer{ s_packet };
    writer.begin_ad();
    device.write_frame_state(writer, gs::Target::Displayed);
    writer.set(gs::Reg::Test, gs::test({ .depth = gs::ZTest::Always }));
    writer.set(gs::Reg::Tex0, gs::tex0({ .block = texture_block,
                                         .width_64 = kSplashWidth / 64,
                                         .psm = gs::Psm::T8,
                                         .width_log2 = 9,
                                         .height_log2 = 8,
                                         .rgba = false,
                                         .function = gs::TexFunction::Decal,
                                         .clut_block = clut_block,
                                         .clut_psm = gs::Psm::Ct32,
                                         .clut_load = gs::ClutLoad::Load }));
    writer.set(gs::Reg::Tex1, gs::tex1({}));
    writer.set(gs::Reg::Clamp, gs::clamp(gs::Wrap::Clamp, gs::Wrap::Clamp));
    writer.set(gs::Reg::Prim,
               gs::prim({ .type = gs::PrimType::Sprite, .textured = true, .coords = gs::TexCoords::Uv }));
    writer.set(gs::Reg::Rgbaq, gs::rgbaq(0x80, 0x80, 0x80, 0x80));
    writer.set(gs::Reg::Uv, gs::uv(8, 8));
    writer.set(gs::Reg::Xyz2, gs::xyz(gs::to_fixed_12_4(x0), gs::to_fixed_12_4(y0), 0));
    writer.set(gs::Reg::Uv, gs::uv(kSplashWidth * 16 + 8, kSplashHeight * 16 + 8));
    writer.set(gs::Reg::Xyz2, gs::xyz(gs::to_fixed_12_4(x0 + kSplashWidth), gs::to_fixed_12_4(y0 + height), 0));
    writer.set(gs::Reg::Finish, gs::finish());
    writer.end_ad();

    dma::send_normal(dma::Channel::Gif, writer.written().first(writer.finish()));
    dma::wait(dma::Channel::Gif, "GIF DMA (the splash)");
    gs::wait_finish("GS FINISH (the splash)");
}

// ------------------------------------------------------------------------------------------------
// Graphics path dumps

#if EMBER_ENABLE_GPU_DUMP

// Where send_fault puts its endless microprogram: in the swap region, past the resident programs.
constexpr u32 kLoopAddress = 1024;

// The micro address of the last MSCAL that went out, for the dumps: the trail sees only the MSCALs
// of the chain in flight.
static u32 s_last_program = 0;

// The program at a micro address, for the dumps.
EMBER_COLD_FN const char* program_name(u32 address)
{
    if (address == kLoopAddress)
    {
        return "the injected endless loop";
    }
    const char* const name = s_state.programs.program_name_for_address(address);
    return name != nullptr ? name : "unknown";
}

// For the graphics path dumps: what CanvasTriangles was doing. Its batch is in one of the two
// double-buffer halves (the layout is the generated header's: the count in qword 0's w lane, the
// XGKICK packet at BatchPacket(count), a tag then two qwords per vertex); each half is described.
EMBER_COLD_FN void describe_vu1(s32 last_mscal)
{
    log::write_always(log::Level::Fatal, log::Channel::Core,
                      "VU1: the renderer's last MSCAL was %u (%s); the chain's last MSCAL %d", s_last_program,
                      program_name(s_last_program), last_mscal);

    debug::gpu::dump_vu1_data("the frame constants' window state and tags", 7, 3);

    for (u32 half = 0; half < 2; ++half)
    {
        const u32 base = vu::kInputBase + half * vu::kInputHalfQwords;
        const u32 count = debug::gpu::vu1_data_word(base, 3) & 0xFFFFu;
        log::write_always(log::Level::Fatal, log::Channel::Core,
                          "VU1: double-buffer half %u (qword %u): a CanvasTriangles batch would hold %u vertices", half,
                          base, count);

        if (count == 0 || count > kMaxBatchVertices)
        {
            log::write_always(log::Level::Fatal, log::Channel::Core,
                              "VU1: count %u is not 3..%u: not a canvas batch, or its head was overwritten", count,
                              kMaxBatchVertices);
            continue;
        }

        const u32 packet = base + static_cast<u32>(canvas::BatchPacket(count));
        debug::gpu::dump_vu1_gif_packet("CanvasTriangles' XGKICK packet", packet,
                                        static_cast<u32>(canvas::kPacketQwords) + 2 * count);
    }
}

// samples/crash-test's broken packets (debug::gpu::inject_fault), sent through the renderer's own
// VIF1 path so its next wait meets a real stall.
EMBER_COLD_FN void send_fault(dma::DisplayList& list, debug::gpu::Fault fault)
{
    // A microprogram that branches to itself, as dvp-as assembles `nop b loop` then `nop nop` (its
    // delay slot): each instruction is its lower word, then its upper. Placed in the swap region.
    alignas(16) static const u32 s_loop_program[4] = { 0x400007FFu, 0x000002FFu, 0x8000033Cu, 0x000002FFu };

    switch (fault)
    {
    case debug::gpu::Fault::GifPacketOpen:
    {
        // A DIRECT of 2 qwords whose IMAGE tag wants 8: the GIF holds PATH2 open for the rest,
        // and the next batch's XGKICK, then the chain's FLUSH, wait for it.
        log::warning(log::Channel::Renderer, "injecting a fault: a GIF packet short of its data on PATH2");
        const std::span<Qword> data = list.cnt(2, vif::kNop, vif::direct(2));
        const gs::GifTag image = gs::image_tag(8, true);
        data[0].dw[0] = image.lo;
        data[0].dw[1] = image.hi;
        data[1].dw[0] = 0;
        data[1].dw[1] = 0;
        break;
    }

    case debug::gpu::Fault::Vu1Loop:
        // VU1 never ends: the next MSCAL, or the chain's FLUSH, waits for it. The upload went
        // behind the program manager's back.
        log::warning(log::Channel::Renderer, "injecting a fault: a VU1 microprogram that never ends");
        sys::write_back(std::span{ s_loop_program });
        list.mpg_upload(kLoopAddress, { static_cast<const Qword*>(static_cast<const void*>(s_loop_program)), 1 });
        list.mscal(kLoopAddress);
        s_state.programs.invalidate();
        break;

    case debug::gpu::Fault::None: return;
    }

    s_last_program = fault == debug::gpu::Fault::Vu1Loop ? kLoopAddress : s_last_program;
}

#endif // EMBER_ENABLE_GPU_DUMP

void set_dump_context()
{
    // The dumps walk the VIF1 chain to where the DMAC stopped (engine/debug/gpu.hpp); dma::Frames
    // points them at each chain it kicks.
    debug::gpu::Context dump_context;

#if EMBER_ENABLE_GPU_DUMP
    dump_context.describe_vu1 = &describe_vu1;
#endif // EMBER_ENABLE_GPU_DUMP

    debug::gpu::set_context(dump_context);
}

// ------------------------------------------------------------------------------------------------
// Static meshes (StaticLit, D-63)

// The draw being sent: written once a draw, unpacked in front of each of its batches.
alignas(16) static vu::StaticLitDraw s_draw_header;

// The passes a draw draws: a displaced surface in wire mode, its first alone.
u32 drawn_passes(const DrawMesh& draw)
{
    const bool wire = draw.kind == MeshKind::Displaced && draw.displacement.wire;
    return wire ? 1u : static_cast<u32>(draw.passes.size());
}

// A draw's distinct textures in pass order, as they are planned and bound.
u32 draw_textures(const DrawMesh& draw, u32 (&out)[kMaxMaterialPasses])
{
    u32 count = 0;
    const u32 passes = drawn_passes(draw);
    for (u32 p = 0; p < passes; ++p)
    {
        const DrawPass& pass = draw.passes[p];
        bool seen = pass.texture == kNoTexture;
        for (u32 i = 0; i < count; ++i)
        {
            seen = seen || out[i] == pass.texture;
        }
        if (!seen)
        {
            out[count++] = pass.texture;
        }
    }
    return count;
}

// The pixels a model unit at w = 1 covers in the draw buffer (texture_lod.hpp): the projection's
// focal over half the buffer's lines (FRAME mode draws half the picture's).
f32 pixels_per_unit(const FrameData& frame)
{
    return frame.focal_y * 0.5f * static_cast<f32>(s_state.device.height());
}

// A pass's GS state: its texture's registers when bound (else the lit colour), its blend, depth
// tested GEQUAL and written by the first pass only, so the others land on its pixels exactly
// (gs-renderer.md: coplanar overlays). A mipmapped texture's K comes from the pass's texels a unit
// against `pixel_scale` (pixels_per_unit).
vu::StaticLitPassRegisters pass_registers(const DrawPass& pass, u32 index, vram::Placement at, f32 pixel_scale)
{
    vu::StaticLitPassRegisters registers;
    const bool textured = pass.texture != kNoTexture && at.resident;
    if (textured)
    {
        const gs::TexFunction function =
            pass.function == TextureFunction::Decal ? gs::TexFunction::Decal : gs::TexFunction::Modulate;
        Sampling sampling{ pass.filter, pass.address_u, pass.address_v, pass.mip_filter, pass.levels, 0 };
        if (pass.levels > 1 && pass.mip_filter != MipFilter::None)
        {
            sampling.k = mesh_lod_k(pass.texel_density_log2, pixel_scale);
        }
        const TextureRegisters texture = texture_registers(pass.texture, pass.palette, at, sampling, function);
        registers.tex0 = texture.tex0;
        registers.tex1 = texture.tex1;
        registers.miptbp1 = texture.miptbp1;
        registers.miptbp2 = texture.miptbp2;
        registers.clamp = texture.clamp;
    }
    registers.alpha = vu::static_lit_alpha(pass.blend, pass.fix);
    // GEQUAL, or ALWAYS without a depth buffer (DepthFormat::None, D-72), where draws paint in the
    // order they come and a later pass lands on its first pass's pixels because they are the same
    // triangles.
    registers.test = s_state.device.depth_test_register();
    registers.zbuf = s_state.device.depth_register(index == 0);
    registers.prim = vu::static_lit_prim(textured, pass.blend);
    return registers;
}

// A draw's textures bound in pass order, each pinned while the next binds, and each pass's
// registers written into `header` (vu::StaticLitDraw: StaticLit's, and the start of Displace's).
// Returns the passes' PRIM as StaticLit sends them.
void bind_draw_passes(dma::DisplayList& list, const DrawMesh& draw, const FrameData& frame, vu::StaticLitDraw& header,
                      vu::StaticLitPassRegisters (&registers)[kMaxMaterialPasses])
{
    const f32 pixel_scale = pixels_per_unit(frame);
    u32 textures[kMaxMaterialPasses];
    vram::Placement placements[kMaxMaterialPasses];
    const u32 texture_count = draw_textures(draw, textures);
    for (u32 i = 0; i < texture_count; ++i)
    {
        placements[i] = s_state.cache.bind(list, textures[i], std::span<const u32>{ textures, i });
    }

    const u32 passes = drawn_passes(draw);
    for (u32 p = 0; p < passes; ++p)
    {
        const DrawPass& pass = draw.passes[p];
        vram::Placement at;
        for (u32 i = 0; i < texture_count; ++i)
        {
            at = textures[i] == pass.texture ? placements[i] : at;
        }
        registers[p] = pass_registers(pass, p, at, pixel_scale);
        vu::set_static_lit_pass(header, p, registers[p]);
    }
}

// A static mesh draw through StaticLit: its header, then its batches REF'd behind it.
void draw_static_mesh(dma::DisplayList& list, u32 entry, const DrawMesh& draw, const FrameData& frame)
{
    const StaticMesh& mesh = s_state.meshes[draw.mesh];
    EMBER_ASSERT(mesh.live && !draw.passes.empty());

    const Mat4 model_view_projection = draw.transform * s_state.frame_constants.view_projection;
    vu::set_static_lit_draw(s_draw_header, model_view_projection, to_model_space(*frame.lights, draw.transform),
                            material_scale(draw.color));
    vu::StaticLitPassRegisters registers[kMaxMaterialPasses];
    bind_draw_passes(list, draw, frame, s_draw_header, registers);

    for (u32 b = 0; b < mesh.batch_count; ++b)
    {
        const vu::StaticLitBatch& batch = mesh.batches[b];
        const std::span<Qword> header =
            list.unpack(vif::UnpackFormat::V4_32, vu::kStaticLitDrawQwords, 0, vif::kNop, vif::UnpackAddress::AddTops);
        std::memcpy(static_cast<void*>(header.data()), &s_draw_header, sizeof(s_draw_header));

        list.ref(
            mesh.buffer.get() + batch.first_qword, batch.qwords, vif::kNop,
            vif::unpack(vif::UnpackFormat::V4_32, batch.qwords, vu::kStaticLitDrawQwords, vif::UnpackAddress::AddTops));
        list.mscal(entry);
    }
}

// PRIM's TME bit alone (POINT, flat, STQ: every other field 0).
constexpr u64 kPrimTextured = gs::prim({ .type = gs::PrimType::Point, .textured = true });

// The patch head being sent: written once a draw, its patch qwords and PRIMs per patch.
alignas(16) static vu::DisplaceHead s_displace_head;

// A displaced surface draw through Displace (D-66): each patch judged on its bounds (culled, sent
// as strips, or as triangles the program clips), its head unpacked at TOPS, its baked points REF'd
// behind it (V4_16, a qword each in VU memory), MSCAL.
void draw_displaced_surface(dma::DisplayList& list, u32 entry, const DrawMesh& draw, const FrameData& frame)
{
    const DisplacedSurface& surface = s_state.surfaces[draw.mesh];
    EMBER_ASSERT(surface.live && !draw.passes.empty());

    const DisplacementImage& image = *surface.desc.image;
    const Displacement& displacement = draw.displacement;
    const u32 quads = displacement.quads;
    const DisplacedShape shape = displaced_shape(surface.desc, displacement.height, quads);

    const Mat4 model_view_projection = draw.transform * s_state.frame_constants.view_projection;
    vu::set_static_lit_draw(s_displace_head.draw, model_view_projection, to_model_space(*frame.lights, draw.transform),
                            displaced_material_scale(draw.color));
    vu::StaticLitPassRegisters registers[kMaxMaterialPasses];
    bind_draw_passes(list, draw, frame, s_displace_head.draw, registers);
    vu::set_displace_shape(s_displace_head.shape, shape);

    // The passes' PRIM for strips and for triangles, rewritten in the head when a patch changes.
    const u32 passes = drawn_passes(draw);
    u64 prims[2][kMaxMaterialPasses] = {};
    for (u32 p = 0; p < passes; ++p)
    {
        const bool textured = (registers[p].prim & kPrimTextured) != 0; // as pass_registers chose
        const PassBlend blend = draw.passes[p].blend;
        prims[0][p] = vu::displace_prim(textured, blend, vu::PatchSend::Strips, displacement.wire);
        prims[1][p] = vu::displace_prim(textured, blend, vu::PatchSend::Triangles, displacement.wire);
    }

    const std::span<const DisplacementPoint> points = image.levels[displacement_level(quads)];
    const u32 patch_points = displacement_patch_points(quads);
    const u32 patch_qwords = displacement_patch_stride(quads) / 2; // two points a qword
    const u32 unpack =
        vif::unpack(vif::UnpackFormat::V4_16, patch_points, vu::kDisplaceHeadQwords, vif::UnpackAddress::AddTops);

    u32 current = 2; // neither: the first patch writes its PRIMs
    for (u32 py = 0; py < kDisplacementPatches; ++py)
    {
        for (u32 px = 0; px < kDisplacementPatches; ++px)
        {
            const vu::PatchSend send =
                vu::classify_patch(model_view_projection, s_state.frame_constants.clip_scale, shape, px, py);
            if (send == vu::PatchSend::Culled)
            {
                continue;
            }

            const u32 list_patch = send == vu::PatchSend::Triangles ? 1u : 0u;
            if (list_patch != current)
            {
                for (u32 p = 0; p < passes; ++p)
                {
                    s_displace_head.draw.passes[p].regs[vu::kStaticLitPassPrim].dw[0] = prims[list_patch][p];
                }
                current = list_patch;
            }
            vu::set_displace_patch(s_displace_head.patch, shape, px, py, list_patch != 0);

            const std::span<Qword> head = list.unpack(vif::UnpackFormat::V4_32, vu::kDisplaceHeadQwords, 0, vif::kNop,
                                                      vif::UnpackAddress::AddTops);
            std::memcpy(static_cast<void*>(head.data()), &s_displace_head, sizeof(s_displace_head));

            const u32 patch = py * kDisplacementPatches + px;
            list.ref(points.data() + patch * displacement_patch_stride(quads), patch_qwords, vif::kNop, unpack);
            list.mscal(entry);
        }
    }
}

// The frame's 3D draws, in order: static meshes through StaticLit, displaced surfaces through
// Displace, each program bound when the kind changes (both fit the swap region together).
void draw_meshes(dma::DisplayList& list, const FrameData& frame)
{
    u32 entry = 0;
    bool bound = false;
    MeshKind kind = MeshKind::Static;
    for (const DrawMesh& draw : frame.draws)
    {
        if (!bound || draw.kind != kind)
        {
            const vu::Program program = draw.kind == MeshKind::Static ? vu::Program::StaticLit : vu::Program::Displace;
            entry = s_state.programs.bind(list, program);
            kind = draw.kind;
            bound = true;
#if EMBER_ENABLE_GPU_DUMP
            s_last_program = s_last_program == kLoopAddress ? s_last_program : entry;
#endif // EMBER_ENABLE_GPU_DUMP
        }

        if (draw.kind == MeshKind::Static)
        {
            draw_static_mesh(list, entry, draw, frame);
        }
        else
        {
            draw_displaced_surface(list, entry, draw, frame);
        }
    }
}

bool init_meshes(const Config& config)
{
    if (!s_state.meshes.init(config.max_static_meshes, mem::Tag::Renderer) ||
        !s_state.surfaces.init(config.max_displaced_surfaces, mem::Tag::Renderer))
    {
        return false;
    }
    s_state.meshes.resize(config.max_static_meshes);
    s_state.surfaces.resize(config.max_displaced_surfaces);
    return true;
}

void shutdown_meshes()
{
    s_state.surfaces.shutdown();
    s_state.meshes.shutdown();
}

bool init_textures(const Config& config)
{
    const u32 max_textures = config.max_textures;
    const u32 max_palettes = config.max_palettes;
    if (!s_state.textures.init(max_textures, mem::Tag::Textures) ||
        !s_state.cache.init(max_textures, kMaxCanvasSprites + kMaxMeshDraws * kMaxMaterialPasses, mem::Tag::Textures) ||
        !s_state.palette_live.init(max_palettes, mem::Tag::Textures) ||
        !s_state.palette_dirty.init(max_palettes, mem::Tag::Textures))
    {
        return false;
    }
    s_state.textures.resize(max_textures);
    s_state.palette_live.resize(max_palettes);
    s_state.palette_dirty.resize(max_palettes);
    s_state.cluts = mem::make_unique<Qword[]>(mem::Tag::Textures, max_palettes * kClutQwords, mem::Alignment::Align16);
    return true;
}

void shutdown_textures()
{
    s_state.cluts.reset();
    s_state.palette_dirty.shutdown();
    s_state.palette_live.shutdown();
    s_state.cache.shutdown();
    s_state.textures.shutdown();
}

// After the device came up (init, or a restart that reset VU1 and the paths): micro memory is
// unknown, so the first frame's binds upload what it draws with.
void start_drawing(u32 canvas_lines)
{
    s_state.programs.invalidate();
    reset_texture_vram(s_state.device);
    init_frame_mapping(s_state.device, canvas_lines);
}

} // namespace

// ------------------------------------------------------------------------------------------------
// Backend

bool Backend::init(const Config& config, sys::Window& /*window*/)
{
    EMBER_VERIFY_MSG(!m_initialized, "renderer backend initialized twice");

    const SplashImage& splash = config.splash != nullptr ? *config.splash : splash::kEmber;
    if (!s_state.device.init(to_gs_mode(config.display), splash.background))
    {
        return false;
    }

    m_width = static_cast<u16>(s_state.device.width());
    m_height = static_cast<u16>(canvas_height(s_state.device));

    draw_splash(splash);

    if (!s_state.frames.init(kChainRingBytes))
    {
        s_state.device.shutdown();
        return false;
    }
    s_state.pipelined = config.pipelined_frames;
    s_state.show_pending = false;

    if (!vu::init_programs(s_state.programs) || !init_textures(config) || !init_meshes(config))
    {
        shutdown_meshes();
        shutdown_textures();
        s_state.programs.shutdown();
        s_state.frames.shutdown();
        s_state.device.shutdown();
        return false;
    }
    s_state.reported = {};

    set_dump_context();
    start_drawing(m_height);

    log::info(log::Channel::Renderer, "Canvas: %u vertices per VU1 batch", kMaxBatchVertices);
    log::info(log::Channel::Renderer, "Display list: 2 x %u KiB chain rings, frames %s", kChainRingBytes / 1024,
              s_state.pipelined ? "pipelined" : "serial");

    m_initialized = true;
    return true;
}

void Backend::shutdown()
{
    if (!m_initialized)
    {
        return;
    }

    drain_frames();
    log::info(log::Channel::Renderer, "Display list: peak chain %u bytes of %u, %u ring restarts",
              s_state.frames.peak_ring_bytes(), kChainRingBytes, s_state.frames.total_ring_restarts());
    s_state.frames.shutdown();
    shutdown_meshes();
    shutdown_textures();
    s_state.programs.shutdown();
    debug::gpu::set_context({});
    s_state.device.shutdown();
    s_state.mode_pending = false;
    m_initialized = false;
}

bool Backend::set_display(const DisplayConfig& display)
{
    EMBER_ASSERT(m_initialized);

    gs::DisplayMode mode = to_gs_mode(display);
    if (mode.standard == gs::Standard::Auto)
    {
        mode.standard = gs::console_standard();
    }

    if (const char* why = gs::validate(mode); why != nullptr)
    {
        log::warning(log::Channel::Renderer, "Display mode rejected: %s", why);
        return false;
    }
    if (!palettes_fit(gs::plan_layout(mode))) [[unlikely]]
    {
        log::warning(log::Channel::Renderer, "Display mode rejected: %u palettes' CLUT slots do not fit its VRAM",
                     s_state.palette_live.size());
        return false;
    }

    s_state.pending_mode = mode;
    s_state.mode_pending = true;
    return true;
}

void Backend::begin_frame()
{
    EMBER_ASSERT(m_initialized);

    if (s_state.mode_pending)
    {
        s_state.mode_pending = false;
        if (!(s_state.pending_mode == s_state.device.mode()))
        {
            // Nothing may be in flight or waiting to be shown across a restart.
            drain_frames();

            const bool restarted = s_state.device.restart(s_state.pending_mode);
            EMBER_VERIFY_MSG(restarted, "the GS did not restart in a mode it accepted");

            m_width = static_cast<u16>(s_state.device.width());
            m_height = static_cast<u16>(canvas_height(s_state.device));
            start_drawing(m_height);
        }
    }

    s_state.device.begin_frame();
}

void Backend::submit(const FrameData& frame, Image* capture)
{
    EMBER_ASSERT(m_initialized);

    dma::Frames& frames = s_state.frames;
    frames.begin_frame();
    dma::DisplayList& list = frames.list();
    const dma::Fence frame_fence = frames.open_fence(); // this frame's chain, once kicked

    // The camera, with the guard band's screen scale, for the frame constants and each draw's MVP.
    vu::set_view_projection(s_state.frame_constants, frame.view_projection, vu::viewport(s_state.device));
    begin_gs_frame(list, frame.clear_color);

#if EMBER_ENABLE_GPU_DUMP
    send_fault(list, debug::gpu::take_fault());
#endif // EMBER_ENABLE_GPU_DUMP

    upload_palettes(list);
    plan_textures(list, frame);

    // 3D first, depth tested.
    draw_meshes(list, frame);

    // The canvas, in its order: triangle batches through CanvasTriangles, sprites through
    // Passthrough. After 3D it is never depth tested, and blends as the frame's state says: the
    // first packet through Passthrough (ordered on PATH1 after the draws' kicks) puts TEST, ZBUF
    // and ALPHA back.
    u32 triangles_entry = 0;
    bool triangles_bound = false;
    SpriteBatch sprites;
    if (!frame.draws.empty())
    {
        put(sprites, gs::Reg::Test, gs::test({ .depth = gs::ZTest::Always }));
        put(sprites, gs::Reg::Zbuf, s_state.device.depth_register(false));
        put(sprites, gs::Reg::Alpha, gs::kAlphaStraight);
    }
    for (const CanvasCommand& command : frame.commands)
    {
        if (command.type == CanvasCommandType::Sprites)
        {
            for (u32 i = command.first; i < command.first + command.count; ++i)
            {
                draw_sprite(list, sprites, frame.sprites[i]);
            }
            continue;
        }

        flush_sprites(list, sprites);
        if (!triangles_bound)
        {
            triangles_entry = s_state.programs.bind(list, vu::Program::CanvasTriangles);
            triangles_bound = true;

#if EMBER_ENABLE_GPU_DUMP
            // An injected endless loop stays the program the dumps name.
            s_last_program = s_last_program == kLoopAddress ? s_last_program : triangles_entry;
#endif // EMBER_ENABLE_GPU_DUMP
        }

        const CanvasVertex* const vertices = frame.vertices.data() + command.first;
        u32 done = 0;
        while (done < command.count)
        {
            const u32 count = next_triangle_batch(command.count - done, kMaxBatchVertices);
            if (count == 0)
            {
                break;
            }

            draw_batch(list, triangles_entry, vertices + done, count);
            done += count;
        }
    }
    flush_sprites(list, sprites);

    // The next frame draws into the other buffer; this one is shown once its chain has drawn.
    const u32 drawn = s_state.device.finish_drawing();

    {
        // Waits for the last frame's chain, shows it at the next vsync, then sends this one.
        EMBER_PROFILE_SCOPE("dl kick");
        frames.kick();
    }

    s_state.show_buffer = drawn;
    s_state.show_fence = frame_fence;
    s_state.show_pending = true;
    frames.set_before_send(&show_pending, nullptr);

    if (!s_state.pipelined || capture != nullptr)
    {
        EMBER_PROFILE_SCOPE("dl drain");
        drain_frames();
    }

#if EMBER_ENABLE_PROFILER
    const dma::FrameStats& stats = frames.stats();
    EMBER_PROFILE_COUNTER("dl kicks", stats.kicks);
    EMBER_PROFILE_COUNTER("dl spr drains", stats.spr_drains);
    EMBER_PROFILE_COUNTER("dl ring restarts", stats.ring_restarts);
    EMBER_PROFILE_COUNTER("dl chain bytes", stats.ring_bytes);
    EMBER_PROFILE_COUNTER("dl gpu wait us", static_cast<u32>(time::cycles_to_us(stats.gpu_wait_cycles)));

    // The program manager's totals, as this frame's share.
    const vu::ProgramStats& programs = s_state.programs.stats();
    EMBER_PROFILE_COUNTER("vu uploads", programs.uploads + programs.library_uploads - s_state.reported.uploads -
                                            s_state.reported.library_uploads);
    EMBER_PROFILE_COUNTER("vu evictions", programs.evictions - s_state.reported.evictions);
    EMBER_PROFILE_COUNTER("vu upload qwords", programs.upload_qwords - s_state.reported.upload_qwords);
    s_state.reported = programs;

    const vram::CacheStats& textures = s_state.cache.stats();
    EMBER_PROFILE_COUNTER("tex uploads", textures.uploads);
    EMBER_PROFILE_COUNTER("tex upload kib", textures.upload_qwords / 64);
    EMBER_PROFILE_COUNTER("tex evictions", textures.evictions);
    EMBER_PROFILE_COUNTER("tex pass evictions", textures.pass_evictions);
    EMBER_PROFILE_COUNTER("tex repacks", textures.repacks);
    EMBER_PROFILE_COUNTER("tex overflows", textures.overflows);
    EMBER_PROFILE_COUNTER("tex fallbacks", textures.fallbacks);
    EMBER_PROFILE_COUNTER("tex resident kib", textures.resident_blocks / 4);
#endif // EMBER_ENABLE_PROFILER

    const vram::CacheStats& cache = s_state.cache.stats();
    s_state.texture_stats.uploads = cache.uploads;
    s_state.texture_stats.upload_kib = cache.upload_qwords / 64;
    s_state.texture_stats.evictions = cache.evictions;
    s_state.texture_stats.fallbacks = cache.fallbacks;

    if (capture != nullptr)
    {
        capture_displayed(*capture);
    }
}

TextureStats Backend::texture_stats() const
{
    return s_state.texture_stats;
}

bool Backend::capture_displayed(Image& out)
{
    EMBER_ASSERT(m_initialized);

    gs::Device& device = s_state.device;
    out.allocate(device.width(), device.height());
    if (!out.valid())
    {
        return false;
    }

    if (!device.capture(gs::Target::Displayed, out.pixels()))
    {
        out.reset();
        return false;
    }
    return true;
}

// ------------------------------------------------------------------------------------------------
// Textures and palettes

bool Backend::create_texture(u32 index, const TextureDesc& desc)
{
    EMBER_ASSERT(m_initialized && index < s_state.textures.size() && !s_state.textures[index].live);

    const gs::Psm psm = to_psm(desc.format);
    Texture& texture = s_state.textures[index];
    texture.image.pixels = { static_cast<const Qword*>(static_cast<const void*>(desc.pixels.data())),
                             desc.pixels.size() / 16 };
    texture.image.psm = psm;
    texture.image.width = desc.width;
    texture.image.height = desc.height;
    texture.image.buffer_width = gs::texture_buffer_width(psm, desc.width);
    texture.image.footprint = gs::texture_footprint_blocks(psm, desc.width, desc.height);
    texture.width_log2 = gs::log2_of(desc.width);
    texture.height_log2 = gs::log2_of(desc.height);
    texture.levels = 1;
    texture.indexed = is_indexed(desc.format);
    texture.live = true;

    // The cache REFs the pixels from here on: what the D-cache holds of them goes to memory now.
    sys::write_back(desc.pixels);
    s_state.cache.add(index, texture.image);
    return true;
}

bool Backend::create_cooked_texture(u32 index, const CookedTextureDesc& desc)
{
    EMBER_ASSERT(m_initialized && index < s_state.textures.size() && !s_state.textures[index].live);

    const gs::Psm psm = to_psm(desc.format);
    Texture& texture = s_state.textures[index];
    texture.image.pixels = { static_cast<const Qword*>(static_cast<const void*>(desc.upload.data())),
                             desc.upload.size() / 16 };
    texture.image.rects = desc.rects;
    texture.image.psm = psm;
    texture.image.width = desc.width;
    texture.image.height = desc.height;
    texture.image.buffer_width = desc.levels[0].buffer_width;
    texture.image.footprint = desc.blocks; // every level's, in one run from the placement
    texture.width_log2 = gs::log2_of(desc.width);
    texture.height_log2 = gs::log2_of(desc.height);
    texture.levels = static_cast<u32>(desc.levels.size());
    texture.indexed = is_indexed(desc.format);
    texture.live = true;

    for (u32 l = 0; l < texture.levels; ++l)
    {
        texture.level_block[l] = desc.levels[l].block;
        texture.level_width_64[l] = desc.levels[l].buffer_width;
    }

    // Level 0 is TEX0's TBP: the image's level 0 sits at its block 0 (first-fit placed it first).
    EMBER_ASSERT(desc.levels[0].block == 0);

    // The cache REFs the upload from here on: what the D-cache holds of it goes to memory now
    // (the loader inflated or read it with the CPU).
    sys::write_back(desc.upload);
    s_state.cache.add(index, texture.image);
    return true;
}

void Backend::update_texture(u32 index, const TextureDesc& desc)
{
    EMBER_ASSERT(m_initialized && index < s_state.textures.size() && s_state.textures[index].live);

    // A chain in flight may still upload from the old pixels: they are the caller's once it is done.
    if (s_state.frames.in_flight())
    {
        drain_frames();
    }

    // Out of VRAM and back in with the new pixels, which the next frame's plan uploads.
    Texture& texture = s_state.textures[index];
    s_state.cache.remove(index);
    texture.image.pixels = { static_cast<const Qword*>(static_cast<const void*>(desc.pixels.data())),
                             desc.pixels.size() / 16 };
    sys::write_back(desc.pixels);
    s_state.cache.add(index, texture.image);
}

void Backend::destroy_texture(u32 index)
{
    EMBER_ASSERT(m_initialized && index < s_state.textures.size() && s_state.textures[index].live);

    // A chain in flight may still upload from the pixels: they are the caller's once it is done.
    if (s_state.frames.in_flight())
    {
        drain_frames();
    }
    s_state.cache.remove(index);
    s_state.textures[index] = {};
}

bool Backend::create_static_mesh(u32 index, const StaticMeshDesc& desc)
{
    EMBER_ASSERT(m_initialized && index < s_state.meshes.size() && !s_state.meshes[index].live);

    const u32 index_count = static_cast<u32>(desc.indices.size());
    const u32 batch_count = vu::static_lit_batch_count(index_count);
    const u32 qwords = vu::static_lit_mesh_qwords(index_count);

    // 64 bytes a vertex, REF'd in place by the frames (fatal if out of memory, as every allocation).
    StaticMesh mesh;
    mesh.buffer = mem::make_unique<Qword[]>(mem::Tag::Renderer, qwords, mem::Alignment::Align64);
    mesh.batches = mem::make_unique<vu::StaticLitBatch[]>(mem::Tag::Renderer, batch_count);

    vu::build_static_lit_batches(desc, { mesh.buffer.get(), qwords }, { mesh.batches.get(), batch_count });
    sys::write_back(std::span<const Qword>{ mesh.buffer.get(), qwords }); // the frames REF it

    mesh.batch_count = batch_count;
    mesh.live = true;
    s_state.meshes[index] = std::move(mesh);
    return true;
}

void Backend::destroy_static_mesh(u32 index)
{
    EMBER_ASSERT(m_initialized && index < s_state.meshes.size() && s_state.meshes[index].live);

    // A chain in flight may still REF the batches.
    if (s_state.frames.in_flight())
    {
        drain_frames();
    }
    s_state.meshes[index] = {};
}

bool Backend::create_displaced_surface(u32 index, const DisplacedSurfaceDesc& desc)
{
    EMBER_ASSERT(m_initialized && index < s_state.surfaces.size() && !s_state.surfaces[index].live);

    // The frames REF the image's points where they are: what the D-cache holds of them goes out.
    for (const std::span<const DisplacementPoint>& level : desc.image->levels)
    {
        sys::write_back(level);
    }
    s_state.surfaces[index] = { desc, true };
    return true;
}

void Backend::destroy_displaced_surface(u32 index)
{
    EMBER_ASSERT(m_initialized && index < s_state.surfaces.size() && s_state.surfaces[index].live);

    // A chain in flight may still REF the image's points.
    if (s_state.frames.in_flight())
    {
        drain_frames();
    }
    s_state.surfaces[index] = {};
}

void Backend::create_palette(u32 index)
{
    EMBER_ASSERT(m_initialized && index < s_state.palette_live.size());
    std::memset(static_cast<void*>(&s_state.cluts[index * kClutQwords]), 0, kClutQwords * 16);
    s_state.palette_live[index] = 1;
    s_state.palette_dirty[index] = 1;
}

void Backend::update_palette(u32 index, std::span<const PaletteColor, kPaletteColors> colors)
{
    EMBER_ASSERT(m_initialized && index < s_state.palette_live.size() && s_state.palette_live[index] != 0);

    // CSM1: in every 32 entries the two middle groups of 8 swap places (gs-renderer.md).
    u32* const clut = static_cast<u32*>(static_cast<void*>(&s_state.cluts[index * kClutQwords]));
    for (u32 i = 0; i < kPaletteColors; ++i)
    {
        const PaletteColor& c = colors[i];
        clut[gs::csm1_index(i)] = static_cast<u32>(c.r) | static_cast<u32>(c.g) << 8 | static_cast<u32>(c.b) << 16 |
                                  static_cast<u32>(c.a) << 24;
    }
    s_state.palette_dirty[index] = 1;
}

void Backend::update_palette_clut(u32 index, std::span<const u32, kPaletteColors> clut)
{
    EMBER_ASSERT(m_initialized && index < s_state.palette_live.size() && s_state.palette_live[index] != 0);

    // A cooked CLUT is the slot's words already: CSM1 order, GS alpha.
    std::memcpy(static_cast<void*>(&s_state.cluts[index * kClutQwords]), clut.data(), clut.size_bytes());
    s_state.palette_dirty[index] = 1;
}

void Backend::destroy_palette(u32 index)
{
    EMBER_ASSERT(m_initialized && index < s_state.palette_live.size());
    s_state.palette_live[index] = 0;
    s_state.palette_dirty[index] = 0;
}

} // namespace ember::renderer
