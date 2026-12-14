// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: backend.cpp
// Brief: renderer::Backend on PS2, on gfx::gs::Device, the GIF/VIF/DMA encoders and VU1.
//
// Each frame is one VIF1 chain built by the display list (dma::Frames, rendering.md §1.2): a
// DIRECT block with the drawing environment and the clear, the screen mapping unpacked into VU1,
// then the canvas triangles in batches (canvas_triangles.vusl), each unpacked inline as CNT payload
// and run by an MSCAL that transforms them to the GS window and XGKICKs them; the chain ends with
// FLUSH and FINISH.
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

#include "ember/engine/assert.hpp"
#include "ember/engine/debug/gpu.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/profile/frame_log.hpp"
#include "ember/engine/profile/frame_profiler.hpp"
#include "ember/engine/ps2/gfx/dma/channel.hpp"
#include "ember/engine/ps2/gfx/dma/frames.hpp"
#include "ember/engine/ps2/gfx/gs/device.hpp"
#include "ember/engine/ps2/gfx/gs/gif.hpp"
#include "ember/engine/ps2/gfx/vif/vif.hpp"
#include "ember/engine/renderer/batching.hpp"
#include "ember/engine/renderer/splash.hpp"
#include "ember/engine/time/time.hpp"

#include "splash/ember.splash.hpp"

#include <kernel.h> // SyncDCache

#include <cstddef>
#include <cstring>

// The program's code symbols, declared by the generated header.
#define VUSL_DECLARE_PROGRAM(name)                                         \
    extern "C" ::u32 name##_CodeStart __attribute__((section(".vudata"))); \
    extern "C" ::u32 name##_CodeEnd __attribute__((section(".vudata")));

#include "vu/canvas_triangles.vusl.hpp"

namespace ember::renderer
{
namespace
{

namespace gs = gfx::gs;
namespace dma = gfx::dma;
namespace vif = gfx::vif;
namespace vu = vusl::CanvasTriangles;

// ------------------------------------------------------------------------------------------------
// Backend internal state

// Vertices per VU1 batch: what the generated layout allows, in whole triangles.
constexpr u32 kMaxBatchVertices =
    next_triangle_batch(static_cast<u32>(vu::kBatchMaxCount), static_cast<u32>(vu::kBatchMaxCount));
static_assert(kMaxBatchVertices >= 3, "VU1 data memory holds a batch of at least one triangle");

static_assert(sizeof(vu::Batch) == vu::kBatchVertices * 16, "the vertices follow the batch head");
static_assert(sizeof(vu::Screen) % 16 == 0, "the screen mapping is whole qwords");
static_assert(sizeof(vu::Vertex) == vu::kBatchVerticesStride * 16, "a vertex is two qwords");

// Two chain rings (budgets.md); a frame that outgrows one restarts it, logged.
constexpr u32 kChainRingBytes = 256 * 1024;

// The DIRECT block that opens a frame: the environment and the clear.
constexpr u32 kFrameStateQwords = 48;

struct State
{
    gs::Device device;
    dma::Frames frames;
    gs::DisplayMode pending_mode;
    bool mode_pending = false;
    bool pipelined = true;

    // The frame drawn last, shown at the next kick (pipelined) or at once.
    u32 show_buffer = 0;
    dma::Fence show_fence = 0; // the frame's chain, which must have drawn before it is shown
    bool show_pending = false;
};

static State s_state;

// Copied into each frame's chain: the screen mapping, and the batch head (its NLOOP set per batch).
alignas(16) static vu::Screen s_screen;
alignas(16) static vu::Batch s_batch_head;

// The PATH3 packet that draws the splash.
alignas(64) static Qword s_packet[48];

#if EMBER_ENABLE_GPU_DUMP
// The micro address of the last MSCAL that went out, for the dumps: the chain buffer is reused for
// every batch, so the trail sees only the MSCALs of the chain in flight. Set once a chain is
// through.
static u32 s_last_program = 0;
#endif // EMBER_ENABLE_GPU_DUMP

// ------------------------------------------------------------------------------------------------
// Display modes

gs::DisplayMode to_gs_mode(const DisplayConfig& display)
{
    gs::DisplayMode mode;
    mode.output = display.output == VideoOutput::Progressive480 ? gs::Output::Progressive480 : gs::Output::Interlaced;
    mode.standard = display.standard == VideoStandard::Ntsc  ? gs::Standard::Ntsc
                    : display.standard == VideoStandard::Pal ? gs::Standard::Pal
                                                             : gs::Standard::Auto;
    mode.interlace = display.interlace == Interlace::Frame ? gs::Interlace::Frame : gs::Interlace::Field;
    mode.frame_format = display.frame_format == FrameFormat::Color16            ? gs::FrameFormat::Color16
                        : display.frame_format == FrameFormat::Color32Display16 ? gs::FrameFormat::Color32Display16
                                                                                : gs::FrameFormat::Color32;
    mode.depth_format =
        display.depth_format == DepthFormat::Depth32 ? gs::DepthFormat::Depth32 : gs::DepthFormat::Depth16;
    return mode;
}

// ------------------------------------------------------------------------------------------------
// Chains

// Writes back data a chain REFs (the microprogram, the fault's loop) from the D-cache.
void write_back(const void* data, usize bytes)
{
    u8* const begin = static_cast<u8*>(const_cast<void*>(data));
    SyncDCache(begin, begin + bytes);
}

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

// A chain of its own, sent and waited for (the microprogram upload).
template<typename Build>
void send_now(Build build)
{
    s_state.frames.begin_frame();
    build(s_state.frames.list());
    s_state.frames.kick();
    s_state.frames.wait_idle();
}

std::span<const Qword> program_code()
{
    const auto* const begin = static_cast<const Qword*>(static_cast<const void*>(&CanvasTriangles_CodeStart));
    const auto* const end = static_cast<const Qword*>(static_cast<const void*>(&CanvasTriangles_CodeEnd));
    return { begin, static_cast<usize>(end - begin) };
}

void upload_vu_program()
{
    const std::span<const Qword> code = program_code();
    write_back(code.data(), code.size_bytes());
    send_now([code](dma::DisplayList& list) { list.mpg_upload(0, code); });
}

// Canvas pixels to the GS window: the canvas's top-left corner is the buffer's, both y axes grow
// down, and a FRAME mode buffer holds every other line of the picture.
void init_screen_mapping(const gs::Device& device, u32 canvas_height)
{
    const f32 y_scale = static_cast<f32>(device.height()) / static_cast<f32>(canvas_height);
    s_screen.scale = { 1.0f, y_scale, 0.0f, 0.0f };
    s_screen.offset = { static_cast<f32>(device.origin_x()), static_cast<f32>(device.origin_y()), 0.0f, 0.0f };

    // Gouraud-shaded, alpha-blended triangles: one GIF tag per batch, RGBAQ + XYZ2 per vertex. The
    // VU program copies the tag into its output packet; NLOOP is set per batch.
    const u64 prim = gs::prim({ .type = gs::PrimType::Triangle, .shading = gs::Shading::Gouraud, .blend = true });
    const gs::GifTag tag =
        gs::gif_tag_with_prim(0, true, gs::GifFlag::Packed, gs::gif_regs(gs::GifReg::Rgbaq, gs::GifReg::Xyz2), prim);
    s_batch_head.tag.dw[0] = tag.lo;
    s_batch_head.tag.dw[1] = tag.hi;
}

// The picture's lines: the canvas's coordinate space.
u32 canvas_height(const gs::Device& device)
{
    return gs::visible_lines(device.mode());
}

// ------------------------------------------------------------------------------------------------
// Frames

// The drawing environment, the clear and the screen mapping: the chain's first commands, so the
// DIRECT block is ordered (nothing runs before it).
void begin_gs_frame(dma::DisplayList& list, Color clear_color)
{
    gs::GifWriter writer = list.begin_direct(kFrameStateQwords);
    writer.begin_ad();
    s_state.device.write_frame_state(writer, gs::Target::Draw);
    s_state.device.write_clear(writer, clear_color);
    writer.end_ad();
    list.end_direct(writer);

    constexpr u32 kScreenQwords = sizeof(vu::Screen) / 16;
    const std::span<Qword> screen =
        list.unpack(vif::UnpackFormat::V4_32, kScreenQwords, static_cast<u32>(vu::kScreenAddress));
    std::memcpy(screen.data(), &s_screen, sizeof(s_screen));
}

// One batch: FLUSH waits for the previous batch's program and its XGKICK, so the unpack never
// overwrites a packet still going to the GS; the batch is written straight into the chain (UNPACKs
// of at most 256 qwords), then MSCAL runs the program.
void draw_batch(dma::DisplayList& list, const CanvasVertex* vertices, u32 count)
{
    EMBER_ASSERT(count > 0 && count <= kMaxBatchVertices && count % 3 == 0);

    s_batch_head.count = static_cast<vusl::int16_lane>(count);
    s_batch_head.tag.dw[0] = (s_batch_head.tag.dw[0] & ~u64{ 0x7FFF }) | count; // NLOOP

    list.flush();

    const u32 head_qwords = static_cast<u32>(vu::kBatchVertices);
    const u32 batch_qwords = head_qwords + count * static_cast<u32>(vu::kBatchVerticesStride);
    const Qword* const head = static_cast<const Qword*>(static_cast<const void*>(&s_batch_head));

    for (u32 done = 0; done < batch_qwords;)
    {
        const u32 part = batch_qwords - done < vif::kMaxUnpackVectors ? batch_qwords - done : vif::kMaxUnpackVectors;
        const std::span<Qword> out =
            list.unpack(vif::UnpackFormat::V4_32, part, static_cast<u32>(vu::kBatchAddress) + done);

        for (u32 i = 0; i < part; ++i)
        {
            const u32 q = done + i;
            if (q < head_qwords)
            {
                out[i] = head[q];
                continue;
            }

            // Two qwords a vertex: its colour, then its position.
            const CanvasVertex& in = vertices[(q - head_qwords) / 2];
            if ((q - head_qwords) % 2 == 0)
            {
                const f32 color[4] = { static_cast<f32>(in.color.r), static_cast<f32>(in.color.g),
                                       static_cast<f32>(in.color.b), static_cast<f32>(in.color.a) };
                std::memcpy(&out[i], color, sizeof(color));
            }
            else
            {
                const f32 position[4] = { in.position.x, in.position.y, 0.0f, 0.0f };
                std::memcpy(&out[i], position, sizeof(position));
            }
        }
        done += part;
    }

    list.mscal(0);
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

// Where send_fault puts its endless microprogram: in micro memory past CanvasTriangles.
constexpr u32 kLoopAddress = 1024;

// For the graphics path dumps: what CanvasTriangles was doing. The layout is the generated
// header's: the batch at kBatchAddress, its count in qword 0's w lane, the XGKICK packet at
// BatchPacket(count) (a tag, then two qwords per vertex).
EMBER_COLD_FN void describe_vu1(s32 last_mscal)
{
    const char* const program = s_last_program == 0              ? "CanvasTriangles"
                                : s_last_program == kLoopAddress ? "the injected endless loop"
                                                                 : "unknown";
    log::write_always(log::Level::Fatal, log::Channel::Core,
                      "VU1: the renderer's last MSCAL was %u (%s); the chain's last MSCAL %d", s_last_program, program,
                      last_mscal);

    const u32 count = debug::gpu::vu1_data_word(vu::kBatchAddress, 3) & 0xFFFFu;
    log::write_always(log::Level::Fatal, log::Channel::Core,
                      "VU1: the CanvasTriangles batch at qword %u holds %u vertices",
                      static_cast<u32>(vu::kBatchAddress), count);

    if (count == 0 || count > kMaxBatchVertices)
    {
        log::write_always(log::Level::Fatal, log::Channel::Core,
                          "VU1: THE BATCH COUNT IS %u, NOT 3..%u: something overwrote the batch head", count,
                          kMaxBatchVertices);
    }
    else
    {
        const u32 packet = static_cast<u32>(vu::kBatchAddress + vu::BatchPacket(count));
        debug::gpu::dump_vu1_gif_packet("CanvasTriangles' XGKICK packet", packet,
                                        static_cast<u32>(vu::kPacketQwords) + 2 * count);
    }

    debug::gpu::dump_vu1_data("the screen and the batch head", vu::kScreenAddress, 4);
}

// samples/crash-test's broken packets (debug::gpu::inject_fault), sent through the renderer's own
// VIF1 path so its next wait meets a real stall.
EMBER_COLD_FN void send_fault(dma::DisplayList& list, debug::gpu::Fault fault)
{
    // A microprogram that branches to itself, as dvp-as assembles `nop b loop` then `nop nop` (its
    // delay slot): each instruction is its lower word, then its upper. Placed in micro memory past
    // CanvasTriangles.
    alignas(16) static const u32 s_loop_program[4] = { 0x400007FFu, 0x000002FFu, 0x8000033Cu, 0x000002FFu };
    static_assert(vu::kInstructions <= kLoopAddress, "the loop must not overwrite CanvasTriangles");

    switch (fault)
    {
    case debug::gpu::Fault::GifPacketOpen:
    {
        // A DIRECT of 2 qwords whose IMAGE tag wants 8: the GIF holds PATH2 open for the rest,
        // and the next batch's FLUSH waits for it.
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
        // VU1 never ends: the next batch's FLUSH waits for it.
        log::warning(log::Channel::Renderer, "injecting a fault: a VU1 microprogram that never ends");
        write_back(s_loop_program, sizeof(s_loop_program));
        list.mpg_upload(kLoopAddress, { static_cast<const Qword*>(static_cast<const void*>(s_loop_program)), 1 });
        list.mscal(kLoopAddress);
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

// After the device came up (init, or a restart that reset VU1 and the paths).
void start_drawing(u32 canvas_lines)
{
    upload_vu_program();
    init_screen_mapping(s_state.device, canvas_lines);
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

    set_dump_context();
    start_drawing(m_height);

    // Generated constants are std::uint32_t (unsigned long on the EE): cast for printf.
    log::info(log::Channel::Renderer, "VU1 program CanvasTriangles (%u instructions, %u vertices per batch)",
              static_cast<u32>(vu::kInstructions), kMaxBatchVertices);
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

    begin_gs_frame(list, frame.clear_color);

#if EMBER_ENABLE_GPU_DUMP
    send_fault(list, debug::gpu::take_fault());
#endif // EMBER_ENABLE_GPU_DUMP

    u32 done = 0;
    while (done < frame.vertex_count)
    {
        const u32 count = next_triangle_batch(frame.vertex_count - done, kMaxBatchVertices);
        if (count == 0)
        {
            break;
        }

        draw_batch(list, frame.vertices + done, count);
        done += count;
    }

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
#endif // EMBER_ENABLE_PROFILER

    if (capture != nullptr)
    {
        capture_displayed(*capture);
    }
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

} // namespace ember::renderer
