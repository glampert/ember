// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: backend.cpp
// Brief: renderer::Backend on PS2, built on ps2sdk's libgraph, libdraw, packet2 and libdma.
//
// Per frame: a GIF packet clears the frame buffer, then the canvas triangles go to VU1 in batches
// (canvas_triangles.vusl), which transforms them to the GS window and XGKICKs them; then the EE
// waits for vsync, asleep on a semaphore the VBLANK_S interrupt signals, so lower-priority threads
// run meanwhile (system.md §1.1). Every transfer completes before the next one starts, and there
// is a single frame buffer. With EMBER_ENABLE_GPU_DUMP every wait on the graphics path gives up after
// about a second and dumps it (engine/debug/gpu.hpp, D-52). Ember's own gfx layer (gs::Device, dma::DisplayList,
// pipelined frames, double buffering) replaces all of this in milestone M3.
//
// Derived from oxide-vcl: samples/hello_triangle/main.cpp (MIT OR Apache-2.0).
// ================================================================================================

#include "ember/engine/renderer/backend.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/debug/gpu.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/ps2/sys/interrupt.hpp"
#include "ember/engine/renderer/batching.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/time/time.hpp"

#include <dma.h>
#include <draw.h>
#include <draw3d.h>
#include <ee_regs.h>
#include <gif_tags.h>
#include <graph.h>
#include <gs_gp.h>
#include <gs_privileged.h>
#include <gs_psm.h>
#include <packet2.h>
#include <packet2_utils.h>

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

// ------------------------------------------------------------------------------------------------
// Backend internal state

namespace vu = vusl::CanvasTriangles;

constexpr int kGsCenter = 2048; // The GS drawing window is centred at (2048, 2048).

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

struct State
{
    framebuffer_t frame;
    zbuffer_t depth;
    packet2_t* gif_packet = nullptr;
    packet2_t* vif_packet = nullptr;
    u16 width = 0;
    u16 height = 0;
};

static State s_state;
static vu::Screen s_screen;
static TriangleBatch s_batch;

#if EMBER_ENABLE_GPU_DUMP
// The micro address of the last MSCAL that went out, for the dumps: the chain buffer is reused for
// every batch, so the trail sees only the MSCALs of the chain in flight. Set once a chain is
// through.
static u32 s_last_program = 0;
#endif // EMBER_ENABLE_GPU_DUMP

// ------------------------------------------------------------------------------------------------
// V-blank handlers

// The vsync wait. Without the handler (setup failed) it falls back to libgraph's spin.
constinit static sys::Semaphore s_vblank;
constinit static sys::ps2::InterruptHandler s_vblank_handler;

#if EMBER_ENABLE_ASSERTS
// Several fields: no VBLANK in this long means the interrupt is lost, not late.
constexpr u32 kVblankWatchdogUs = 100'000;
#endif // EMBER_ENABLE_ASSERTS

void on_vblank(sys::Semaphore& vblank)
{
    vblank.signal_from_interrupt(); // a signal already pending stays one (max 1)
}

void init_vblank_wait()
{
    if (!s_vblank.init(0, 1, "vblank") || !s_vblank_handler.install(sys::ps2::Intc::VblankStart, &on_vblank, s_vblank))
    {
        s_vblank.shutdown();
        log::warning(log::Channel::Renderer, "No VBLANK interrupt; the vsync wait spins");
    }
}

void shutdown_vblank_wait()
{
    s_vblank_handler.uninstall();
    s_vblank.shutdown();
}

// Waits for the next VBLANK start, as graph_wait_vsync() does, but asleep.
void wait_vblank()
{
    if (!s_vblank_handler.installed())
    {
        graph_wait_vsync(); // ember-lint: allow(thread-api)
        return;
    }

    // A signal left from an earlier field would end the wait at once.
    while (s_vblank.try_wait())
    {
    }

#if EMBER_ENABLE_ASSERTS
    if (!s_vblank.wait_for(kVblankWatchdogUs)) [[unlikely]]
    {
        fatal_error("renderer: no VBLANK interrupt for %u ms", kVblankWatchdogUs / 1000);
    }
#else  // EMBER_ENABLE_ASSERTS
    s_vblank.wait();
#endif // EMBER_ENABLE_ASSERTS
}

// ------------------------------------------------------------------------------------------------
// The graphics path's waits

// Every wait on the path goes through these. With EMBER_ENABLE_GPU_DUMP one that outlasts a second
// is a stall, not slow hardware: a frame's drawing takes tens of microseconds and a frame 16 ms
// (quake2-ps2's figure), and a second is well inside COP0 Count's 14.6 s wrap. The dump then
// shows a microprogram that did not end, a GS packet that never reached EOP, or a chain that did
// not finish, while the registers still hold it. Without the switch they are libdma's and
// libdraw's own waits, with no deadline.

constexpr u32 kDmaChcrStart = 1u << 8; // Dn_CHCR.STR: set while the channel transfers
constexpr u32 kGsCsrFinish = 1u << 1;  // CSR.FINISH: the GS drew everything before a FINISH

#if EMBER_ENABLE_GPU_DUMP
constexpr u32 kStallCycles = time::kCyclesPerSecond;

template<typename Done>
void wait_until(Done done, const char* what)
{
    const u32 start = time::cycles();
    while (!done())
    {
        if (time::cycles() - start >= kStallCycles) [[unlikely]]
        {
            debug::gpu::report_stall(what);
        }
    }
}
#endif // EMBER_ENABLE_GPU_DUMP

// VIF1's DMA channel (VU1 batches, microprogram uploads).
void wait_vif1(const char* what)
{
#if EMBER_ENABLE_GPU_DUMP
    wait_until([] { return (*R_EE_D1_CHCR & kDmaChcrStart) == 0; }, what);
#else // EMBER_ENABLE_GPU_DUMP
    static_cast<void>(what);
    dma_channel_wait(DMA_CHANNEL_VIF1, 0);
#endif
}

// The GIF's DMA channel (PATH3: GS state, clears).
void wait_gif(const char* what)
{
#if EMBER_ENABLE_GPU_DUMP
    wait_until([] { return (*R_EE_D2_CHCR & kDmaChcrStart) == 0; }, what);
#else  // EMBER_ENABLE_GPU_DUMP
    static_cast<void>(what);
    dma_wait_fast();
#endif // EMBER_ENABLE_GPU_DUMP
}

// The GS's FINISH event, then acknowledged, as libdraw's draw_wait_finish does.
void wait_gs_finish(const char* what)
{
    volatile u64* const csr = GS_REG_CSR;

#if EMBER_ENABLE_GPU_DUMP
    wait_until([csr] { return (*csr & kGsCsrFinish) != 0; }, what);
#else  // EMBER_ENABLE_GPU_DUMP
    static_cast<void>(what);
    while ((*csr & kGsCsrFinish) == 0)
    {
    }
#endif // EMBER_ENABLE_GPU_DUMP

    *csr = *csr | kGsCsrFinish;
}

void upload_vu_program()
{
    const ::u32 size =
        packet2_utils_get_packet_size_for_program(&CanvasTriangles_CodeStart, &CanvasTriangles_CodeEnd) + 1;
    packet2_t* packet = packet2_create(static_cast<u16>(size), P2_TYPE_NORMAL, P2_MODE_CHAIN, 1);

    packet2_vif_add_micro_program(packet, 0, &CanvasTriangles_CodeStart, &CanvasTriangles_CodeEnd);
    packet2_utils_vu_add_end_tag(packet);

    dma_channel_send_packet2(packet, DMA_CHANNEL_VIF1, 1);
    wait_vif1("VIF1 chain (the microprogram upload)");
    packet2_free(packet);
}

void init_gs(u16 width, u16 height)
{
    // TODO(M3): take the frame buffer and depth buffer formats from renderer::Config.
    framebuffer_t& frame = s_state.frame;
    frame.width = width;
    frame.height = height;
    frame.mask = 0;
    frame.psm = GS_PSM_32;
    frame.address = static_cast<unsigned int>(graph_vram_allocate(width, height, GS_PSM_32, GRAPH_ALIGN_PAGE));

    // TODO(M3): take the frame buffer and depth buffer formats from renderer::Config.
    zbuffer_t& depth = s_state.depth;
    depth.enable = DRAW_DISABLE;
    depth.mask = 1;
    depth.method = ZTEST_METHOD_ALLPASS;
    depth.zsm = GS_ZBUF_32;
    depth.address = 0;

    graph_initialize(static_cast<int>(frame.address), width, height, GS_PSM_32, 0, 0);

    // Blending: (Cs - Cd) * As + Cd, with alpha 0x80 = 1.0 (kColorAlphaOpaque), so opaque colours
    // replace the destination exactly.
    blend_t blend;
    blend.color1 = BLEND_COLOR_SOURCE;
    blend.color2 = BLEND_COLOR_DEST;
    blend.alpha = BLEND_ALPHA_SOURCE;
    blend.color3 = BLEND_COLOR_DEST;
    blend.fixed_alpha = 0x80;

    packet2_t* packet = packet2_create(20, P2_TYPE_NORMAL, P2_MODE_NORMAL, 0);
    packet2_update(packet, draw_setup_environment(packet->next, 0, &frame, &depth));
    packet2_update(packet, draw_primitive_xyoffset(packet->next, 0, kGsCenter - width / 2, kGsCenter - height / 2));
    packet2_update(packet, draw_alpha_blending(packet->next, 0, &blend));
    packet2_update(packet, draw_finish(packet->next));

    dma_channel_send_packet2(packet, DMA_CHANNEL_GIF, 1);
    wait_gif("GIF DMA (the GS setup)");
    packet2_free(packet);
}

void init_screen_mapping(u16 width, u16 height)
{
    // Canvas pixels to the GS window: the canvas's top-left corner is the window's top-left
    // corner, and both y axes grow down.
    s_screen.scale = { 1.0f, 1.0f, 0.0f, 0.0f };
    s_screen.offset = { static_cast<f32>(kGsCenter - width / 2), static_cast<f32>(kGsCenter - height / 2), 0.0f, 0.0f };

    // Gouraud-shaded, alpha-blended triangles: one GIF tag per batch, RGBAQ + XYZ2 per vertex.
    // The VU program copies the tag into its output packet.
    const u64 prim = GS_SET_PRIM(PRIM_TRIANGLE, PRIM_SHADE_GOURAUD, DRAW_DISABLE, DRAW_DISABLE, DRAW_ENABLE,
                                 DRAW_DISABLE, PRIM_MAP_ST, 0, PRIM_UNFIXED);
    s_batch.head.tag.dw[1] = DRAW_RGBAQ_REGLIST;
    s_batch.head.tag.dw[0] = GIF_SET_TAG(0, 1, 1, prim, GIF_FLG_PACKED, 2); // NLOOP set per batch.
}

void clear(Color color)
{
    const u16 width = s_state.width;
    const u16 height = s_state.height;

    packet2_t* packet = s_state.gif_packet;
    packet2_reset(packet, 0);
    packet2_update(packet, draw_clear(packet->next, 0, kGsCenter - width / 2, kGsCenter - height / 2, width, height,
                                      color.r, color.g, color.b));
    packet2_update(packet, draw_finish(packet->next));

    dma_channel_send_packet2(packet, DMA_CHANNEL_GIF, 1);
    wait_gif("GIF DMA (the clear)");
    wait_gs_finish("GS FINISH (the clear)");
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

    packet2_t* packet = s_state.vif_packet;
    packet2_reset(packet, 0);

    packet2_chain_open_cnt(packet, 0, 0, 0);
    packet2_vif_flush(packet, 0);
    packet2_vif_nop(packet, 0);
    packet2_chain_close_tag(packet);

    packet2_utils_vu_add_unpack_data(packet, vu::kScreenAddress, &s_screen, sizeof(s_screen) / 16, 0);
    packet2_utils_vu_add_unpack_data(packet, vu::kBatchAddress, &s_batch, batch_qwords, 0);
    packet2_utils_vu_add_start_program(packet, 0);
    packet2_utils_vu_add_end_tag(packet);

    dma_channel_send_packet2(packet, DMA_CHANNEL_VIF1, 1); // Flushes the data cache: the REFs read EE memory.
    wait_vif1("VIF1 chain (a CanvasTriangles batch)");

#if EMBER_ENABLE_GPU_DUMP
    s_last_program = 0; // only once the chain is through: a stall at its FLUSH is before its MSCAL
#endif                  // EMBER_ENABLE_GPU_DUMP
}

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
    alignas(16) static u32 s_loop_program[4] = { 0x400007FFu, 0x000002FFu, 0x8000033Cu, 0x000002FFu };
    static_assert(vu::kInstructions <= kLoopAddress, "the loop must not overwrite CanvasTriangles");

    packet2_t* packet = s_state.vif_packet;
    packet2_reset(packet, 0);

    switch (fault)
    {
    case debug::gpu::Fault::GifPacketOpen:
        // A DIRECT of 2 qwords whose IMAGE tag wants 8: the GIF holds PATH2 open for the rest,
        // and the next batch's FLUSH waits for it.
        log::warning(log::Channel::Renderer, "injecting a fault: a GIF packet short of its data on PATH2");
        packet2_chain_open_cnt(packet, 0, 0, 0);
        packet2_vif_nop(packet, 0);
        packet2_vif_open_direct(packet, 0);
        packet2_add_2x_s64(packet, static_cast<s64>(GIF_SET_TAG(8, 1, 0, 0, GIF_FLG_IMAGE, 0)), 0);
        packet2_add_2x_s64(packet, 0, 0);
        packet2_vif_close_direct_manual(packet, 2);
        packet2_chain_close_tag(packet);
        break;

    case debug::gpu::Fault::Vu1Loop:
        // VU1 never ends: the next batch's FLUSH waits for it.
        log::warning(log::Channel::Renderer, "injecting a fault: a VU1 microprogram that never ends");
        packet2_vif_add_micro_program(packet, kLoopAddress, s_loop_program, s_loop_program + 4);
        packet2_chain_open_cnt(packet, 0, 0, 0);
        packet2_vif_nop(packet, 0);
        packet2_vif_mscal(packet, kLoopAddress, 0);
        packet2_chain_close_tag(packet);
        break;

    case debug::gpu::Fault::None: return;
    }

    packet2_utils_vu_add_end_tag(packet);
    dma_channel_send_packet2(packet, DMA_CHANNEL_VIF1, 1); // flushes the data cache: the MPG REFs it
    wait_vif1("VIF1 chain (the injected fault)");
    s_last_program = fault == debug::gpu::Fault::Vu1Loop ? kLoopAddress : s_last_program;
}

#endif // EMBER_ENABLE_GPU_DUMP

} // namespace

// ------------------------------------------------------------------------------------------------
// Backend

bool Backend::init(const Config& config, sys::Window& /*window*/)
{
    EMBER_VERIFY_MSG(!m_initialized, "renderer backend initialized twice");

    s_state.width = config.width;
    s_state.height = config.height;

    dma_channel_initialize(DMA_CHANNEL_GIF, nullptr, 0);
    dma_channel_initialize(DMA_CHANNEL_VIF1, nullptr, 0);
    dma_channel_fast_waits(DMA_CHANNEL_GIF);

    init_gs(config.width, config.height);
    init_vblank_wait();
    upload_vu_program();
    init_screen_mapping(config.width, config.height);

    s_state.gif_packet = packet2_create(80, P2_TYPE_NORMAL, P2_MODE_NORMAL, 0);
    s_state.vif_packet = packet2_create(16, P2_TYPE_NORMAL, P2_MODE_CHAIN, 1);
    EMBER_VERIFY(s_state.gif_packet != nullptr && s_state.vif_packet != nullptr);

    // The dumps walk the VIF1 chain to where the DMAC stopped (engine/debug/gpu.hpp).
    debug::gpu::Context dump_context;
    dump_context.chain = { static_cast<const Qword*>(static_cast<const void*>(s_state.vif_packet->base)),
                           s_state.vif_packet->max_qwords_count };
#if EMBER_ENABLE_GPU_DUMP
    dump_context.describe_vu1 = &describe_vu1;
#endif // EMBER_ENABLE_GPU_DUMP

    debug::gpu::set_context(dump_context);

    // Generated constants are std::uint32_t (unsigned long on the EE): cast for printf.
    log::info(log::Channel::Renderer,
              "GS %ux%u PSMCT32, VU1 program CanvasTriangles (%u instructions, %u vertices per batch)",
              static_cast<u32>(config.width), static_cast<u32>(config.height), static_cast<u32>(vu::kInstructions),
              kMaxBatchVertices);

    m_initialized = true;
    return true;
}

void Backend::shutdown()
{
    if (!m_initialized)
    {
        return;
    }

    shutdown_vblank_wait();
    debug::gpu::set_context({});
    packet2_free(s_state.vif_packet);
    packet2_free(s_state.gif_packet);
    s_state.vif_packet = nullptr;
    s_state.gif_packet = nullptr;

    m_initialized = false;
}

void Backend::submit(const FrameData& frame)
{
    EMBER_ASSERT(m_initialized);

    clear(frame.clear_color);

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

    wait_vblank();
}

} // namespace ember::renderer
