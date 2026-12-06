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
// is a single frame buffer. Ember's own gfx layer (gs::Device, dma::DisplayList, pipelined frames, double
// buffering) replaces all of this in milestone M3.
//
// Derived from oxide-vcl: samples/hello_triangle/main.cpp (MIT OR Apache-2.0).
// ================================================================================================

#include "ember/engine/renderer/backend.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/ps2/sys/interrupt.hpp"
#include "ember/engine/renderer/batching.hpp"
#include "ember/engine/sys/thread.hpp"

#include <dma.h>
#include <draw.h>
#include <draw3d.h>
#include <gif_tags.h>
#include <graph.h>
#include <gs_gp.h>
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

void upload_vu_program()
{
    const ::u32 size =
        packet2_utils_get_packet_size_for_program(&CanvasTriangles_CodeStart, &CanvasTriangles_CodeEnd) + 1;
    packet2_t* packet = packet2_create(static_cast<u16>(size), P2_TYPE_NORMAL, P2_MODE_CHAIN, 1);

    packet2_vif_add_micro_program(packet, 0, &CanvasTriangles_CodeStart, &CanvasTriangles_CodeEnd);
    packet2_utils_vu_add_end_tag(packet);

    dma_channel_send_packet2(packet, DMA_CHANNEL_VIF1, 1);
    dma_channel_wait(DMA_CHANNEL_VIF1, 0);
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
    dma_wait_fast();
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
    dma_wait_fast();
    draw_wait_finish();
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
    dma_channel_wait(DMA_CHANNEL_VIF1, 0);
}

} // namespace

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
