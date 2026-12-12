// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: backend.cpp
// Brief: renderer::Backend on PS2, on gfx::gs::Device, the GIF/VIF/DMA encoders and VU1.
//
// Per frame: a PATH3 packet sets the drawing environment and clears the draw buffer, then the
// canvas triangles go to VU1 in batches (canvas_triangles.vusl), which transforms them to the GS
// window and XGKICKs them; a FLUSH and a FINISH over PATH2 end the frame, and the device presents
// it at the next vsync (asleep on a semaphore the VBLANK_S interrupt signals, so lower-priority
// threads run meanwhile, system.md §1.1). Every transfer completes before the next one starts;
// dma::DisplayList and pipelined frames replace that later in M3. Every wait on the graphics path
// gives up after about a second with EMBER_ENABLE_GPU_DUMP and dumps it (engine/debug/gpu.hpp,
// D-52).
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
#include "ember/engine/ps2/gfx/dma/chain.hpp"
#include "ember/engine/ps2/gfx/dma/channel.hpp"
#include "ember/engine/ps2/gfx/gs/device.hpp"
#include "ember/engine/ps2/gfx/gs/gif.hpp"
#include "ember/engine/ps2/gfx/vif/vif.hpp"
#include "ember/engine/renderer/batching.hpp"
#include "ember/engine/renderer/splash.hpp"

#include "splash/ember.splash.hpp"

#include <kernel.h> // SyncDCache

#include <cstddef>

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

// A batch as VU1 reads it: the generated Batch head, then the vertices.
struct alignas(16) TriangleBatch
{
    vu::Batch head;
    vu::Vertex vertices[kMaxBatchVertices];
};

static_assert(offsetof(TriangleBatch, vertices) == vu::kBatchVertices * 16, "vertices follow the head");
static_assert(sizeof(vu::Screen) % 16 == 0, "the screen mapping is whole qwords");

struct State
{
    gs::Device device;
    gs::DisplayMode pending_mode;
    bool mode_pending = false;
};

static State s_state;
alignas(64) static vu::Screen s_screen;
alignas(64) static TriangleBatch s_batch;

// The VIF1 chain of one batch (or the microprogram upload, or the frame's end), and the PATH3
// packet that opens a frame or draws the splash.
alignas(64) static Qword s_chain[32];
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
// VIF1 chains

// Writes back what a chain REFs, then sends the chain and waits for it.
void write_back(const void* data, usize bytes)
{
    u8* const begin = static_cast<u8*>(const_cast<void*>(data));
    SyncDCache(begin, begin + bytes);
}

void send_vif1(const dma::ChainBuilder& chain, const char* what)
{
    dma::send_chain(dma::Channel::Vif1, chain.written());
    dma::wait(dma::Channel::Vif1, what);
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
    dma::ChainBuilder chain{ s_chain };
    chain.mpg_upload(0, code);
    chain.end();

    write_back(code.data(), code.size_bytes());
    send_vif1(chain, "VIF1 chain (the microprogram upload)");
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
    s_batch.head.tag.dw[0] = tag.lo;
    s_batch.head.tag.dw[1] = tag.hi;
}

// The picture's lines: the canvas's coordinate space.
u32 canvas_height(const gs::Device& device)
{
    return gs::visible_lines(device.mode());
}

// ------------------------------------------------------------------------------------------------
// Frames

void begin_gs_frame(Color clear_color)
{
    gs::GifWriter writer{ s_packet };
    writer.begin_ad();
    s_state.device.write_frame_state(writer, gs::Target::Draw);
    s_state.device.write_clear(writer, clear_color);
    writer.end_ad();

    dma::send_normal(dma::Channel::Gif, writer.written().first(writer.finish()));
    dma::wait(dma::Channel::Gif, "GIF DMA (the frame's environment and clear)");
}

// Sends one batch to VU1 and runs the program. The leading FLUSH waits for the previous batch's
// program and its XGKICK, so the unpack never overwrites a packet still being sent to the GS.
void draw_batch(const CanvasVertex* vertices, u32 count)
{
    EMBER_ASSERT(count > 0 && count <= kMaxBatchVertices && count % 3 == 0);

    s_batch.head.count = static_cast<vusl::int16_lane>(count);
    s_batch.head.tag.dw[0] = (s_batch.head.tag.dw[0] & ~u64{ 0x7FFF }) | count; // NLOOP

    for (u32 i = 0; i < count; ++i)
    {
        const CanvasVertex& in = vertices[i];
        vu::Vertex& out = s_batch.vertices[i];

        out.color = { static_cast<f32>(in.color.r), static_cast<f32>(in.color.g), static_cast<f32>(in.color.b),
                      static_cast<f32>(in.color.a) };
        out.pos = { in.position.x, in.position.y, 0.0f, 0.0f };
    }

    const u32 batch_qwords = static_cast<u32>(vu::kBatchVertices + count * vu::kBatchVerticesStride);

    dma::ChainBuilder chain{ s_chain };
    chain.open_cnt(vif::kFlush, vif::kNop);
    chain.close_cnt();

    constexpr u32 kScreenQwords = sizeof(vu::Screen) / 16;
    chain.ref(&s_screen, kScreenQwords, vif::kNop,
              vif::unpack(vif::UnpackFormat::V4_32, kScreenQwords, static_cast<u32>(vu::kScreenAddress)));

    // UNPACK moves at most 256 vectors.
    const Qword* const batch = static_cast<const Qword*>(static_cast<const void*>(&s_batch));
    for (u32 done = 0; done < batch_qwords;)
    {
        const u32 part = batch_qwords - done < vif::kMaxUnpackVectors ? batch_qwords - done : vif::kMaxUnpackVectors;
        chain.ref(batch + done, part, vif::kNop,
                  vif::unpack(vif::UnpackFormat::V4_32, part, static_cast<u32>(vu::kBatchAddress) + done));
        done += part;
    }

    chain.end(vif::kNop, vif::mscal(0));

    write_back(&s_screen, sizeof(s_screen));
    write_back(&s_batch, static_cast<usize>(batch_qwords) * 16);
    send_vif1(chain, "VIF1 chain (a CanvasTriangles batch)");

#if EMBER_ENABLE_GPU_DUMP
    s_last_program = 0; // only once the chain is through: a stall at its FLUSH is before its MSCAL
#endif                  // EMBER_ENABLE_GPU_DUMP
}

// After the last batch: FLUSH waits for VU1 and its XGKICK, then a FINISH over PATH2 marks the
// frame drawn.
void end_gs_frame()
{
    dma::ChainBuilder chain{ s_chain };
    chain.open_direct(vif::kFlush);
    gs::GifWriter writer{ chain.append(2) };
    writer.begin_ad();
    writer.set(gs::Reg::Finish, gs::finish());
    writer.end_ad();
    writer.finish();
    chain.close_cnt();
    chain.end();

    send_vif1(chain, "VIF1 chain (the frame's FLUSH and FINISH)");
    gs::wait_finish("GS FINISH (the frame)");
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
EMBER_COLD_FN void send_fault(debug::gpu::Fault fault)
{
    // A microprogram that branches to itself, as dvp-as assembles `nop b loop` then `nop nop` (its
    // delay slot): each instruction is its lower word, then its upper. Placed in micro memory past
    // CanvasTriangles.
    alignas(16) static const u32 s_loop_program[4] = { 0x400007FFu, 0x000002FFu, 0x8000033Cu, 0x000002FFu };
    static_assert(vu::kInstructions <= kLoopAddress, "the loop must not overwrite CanvasTriangles");

    dma::ChainBuilder chain{ s_chain };

    switch (fault)
    {
    case debug::gpu::Fault::GifPacketOpen:
    {
        // A DIRECT of 2 qwords whose IMAGE tag wants 8: the GIF holds PATH2 open for the rest,
        // and the next batch's FLUSH waits for it.
        log::warning(log::Channel::Renderer, "injecting a fault: a GIF packet short of its data on PATH2");
        chain.open_direct(vif::kNop);
        const std::span<Qword> data = chain.append(2);
        const gs::GifTag image = gs::image_tag(8, true);
        data[0].dw[0] = image.lo;
        data[0].dw[1] = image.hi;
        data[1].dw[0] = 0;
        data[1].dw[1] = 0;
        chain.close_cnt();
        chain.end();
        break;
    }

    case debug::gpu::Fault::Vu1Loop:
        // VU1 never ends: the next batch's FLUSH waits for it.
        log::warning(log::Channel::Renderer, "injecting a fault: a VU1 microprogram that never ends");
        chain.mpg_upload(kLoopAddress, { static_cast<const Qword*>(static_cast<const void*>(s_loop_program)), 1 });
        chain.end(vif::kNop, vif::mscal(kLoopAddress));
        break;

    case debug::gpu::Fault::None: return;
    }

    write_back(s_loop_program, sizeof(s_loop_program));
    send_vif1(chain, "VIF1 chain (the injected fault)");
    s_last_program = fault == debug::gpu::Fault::Vu1Loop ? kLoopAddress : s_last_program;
}

#endif // EMBER_ENABLE_GPU_DUMP

void set_dump_context()
{
    // The dumps walk the VIF1 chain to where the DMAC stopped (engine/debug/gpu.hpp).
    debug::gpu::Context dump_context;
    dump_context.chain = { s_chain, sizeof(s_chain) / sizeof(s_chain[0]) };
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
    start_drawing(m_height);
    set_dump_context();

    // Generated constants are std::uint32_t (unsigned long on the EE): cast for printf.
    log::info(log::Channel::Renderer, "VU1 program CanvasTriangles (%u instructions, %u vertices per batch)",
              static_cast<u32>(vu::kInstructions), kMaxBatchVertices);

    m_initialized = true;
    return true;
}

void Backend::shutdown()
{
    if (!m_initialized)
    {
        return;
    }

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

    begin_gs_frame(frame.clear_color);

#if EMBER_ENABLE_GPU_DUMP
    send_fault(debug::gpu::take_fault());
#endif // EMBER_ENABLE_GPU_DUMP

    u32 done = 0;
    while (done < frame.vertex_count)
    {
        const u32 count = next_triangle_batch(frame.vertex_count - done, kMaxBatchVertices);
        if (count == 0)
        {
            break;
        }

        draw_batch(frame.vertices + done, count);
        done += count;
    }

    end_gs_frame();
    s_state.device.present(gs::PresentMode::Immediate);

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
