// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: hello_ps2.cpp
// Brief: PS2 half of hello-triangle. Exercises the M0 build pipeline end to end:
//          - the VUSL program (hello_triangle.vusl -> oxide-vusl -> dvp-as) runs on VU1;
//          - the generated header (vu/hello_triangle.vusl.hpp) is the EE<->VU layout contract;
//          - an IOP module embedded with ember_embed_irx() is started from EE memory.
//
// The GS setup uses ps2sdk's libgraph/libdraw/packet2 directly; Ember's own gfx layer
// (gs::Device, dma::DisplayList) replaces it in milestone M3.
// Derived from oxide-vcl: samples/hello_triangle/main.cpp (MIT OR Apache-2.0).
// ================================================================================================

#include "hello.hpp"

#include "ember/engine/log.hpp"
#include "ember/engine/ps2/sys/irx.hpp"

#include <dma.h>
#include <draw.h>
#include <draw3d.h>
#include <gif_tags.h>
#include <graph.h>
#include <gs_gp.h>
#include <gs_psm.h>
#include <kernel.h>
#include <loadfile.h>
#include <packet2.h>
#include <packet2_utils.h>
#include <sbv_patches.h>
#include <sifrpc.h>

#include <cstddef>

// The program's code symbols, declared by the generated header.
#define VUSL_DECLARE_PROGRAM(name)                                         \
    extern "C" ::u32 name##_CodeStart __attribute__((section(".vudata"))); \
    extern "C" ::u32 name##_CodeEnd __attribute__((section(".vudata")));
#include "vu/hello_triangle.vusl.hpp"

EMBER_DECLARE_IRX(libsd);

namespace hello_triangle
{
namespace
{

using namespace ember;
namespace vu = vusl::HelloTriangle;

constexpr int kWidth = 640;
constexpr int kHeight = 448;
constexpr int kGsCenter = 2048; // The GS drawing window is centred at (2048, 2048).

// The batch as VU1 reads it: the generated Batch head, then the vertices.
struct alignas(16) TriangleBatch
{
    vu::Batch head;
    vu::Vertex vertices[3];
};
static_assert(offsetof(TriangleBatch, vertices) == vu::kBatchVertices * 16, "vertices follow the head");
static_assert(vu::kBatchMaxCount >= 3, "VU1 data memory holds the batch and the packet built after it");

vu::Screen s_screen;
TriangleBatch s_batch;

// Starts the embedded libsd module on the IOP. Proves ember_embed_irx() end to end; the real
// module manager (ember::sys::iop::ModuleManager) arrives in milestone M2.
void start_embedded_module()
{
    SifInitRpc(0);
    sbv_patch_enable_lmb(); // Lets LOADFILE take modules from EE memory.

    const sys::iop::IrxImage image = EMBER_IRX_IMAGE(libsd);
    int module_result = 0;
    const int module_id = SifExecModuleBuffer(const_cast<u8*>(image.data), image.size, 0, nullptr, &module_result);
    if (module_id < 0)
    {
        log::error(log::Channel::Iop, "libsd.irx (%u bytes, embedded) failed to load: %d", image.size, module_id);
        return;
    }
    log::info(log::Channel::Iop, "libsd.irx (%u bytes, embedded at %p) started: id %d, result %d", image.size,
              static_cast<const void*>(image.data), module_id, module_result);
}

void upload_vu_program()
{
    const ::u32 size = packet2_utils_get_packet_size_for_program(&HelloTriangle_CodeStart, &HelloTriangle_CodeEnd) + 1;
    packet2_t* packet = packet2_create(static_cast<u16>(size), P2_TYPE_NORMAL, P2_MODE_CHAIN, 1);
    packet2_vif_add_micro_program(packet, 0, &HelloTriangle_CodeStart, &HelloTriangle_CodeEnd);
    packet2_utils_vu_add_end_tag(packet);
    dma_channel_send_packet2(packet, DMA_CHANNEL_VIF1, 1);
    dma_channel_wait(DMA_CHANNEL_VIF1, 0);
    packet2_free(packet);
}

void init_gs(framebuffer_t* frame, zbuffer_t* depth)
{
    frame->width = kWidth;
    frame->height = kHeight;
    frame->mask = 0;
    frame->psm = GS_PSM_32;
    frame->address = static_cast<unsigned int>(graph_vram_allocate(kWidth, kHeight, GS_PSM_32, GRAPH_ALIGN_PAGE));

    depth->enable = DRAW_DISABLE;
    depth->mask = 1;
    depth->method = ZTEST_METHOD_ALLPASS;
    depth->zsm = GS_ZBUF_32;
    depth->address = 0;

    graph_initialize(static_cast<int>(frame->address), kWidth, kHeight, GS_PSM_32, 0, 0);

    packet2_t* packet = packet2_create(20, P2_TYPE_NORMAL, P2_MODE_NORMAL, 0);
    packet2_update(packet, draw_setup_environment(packet->next, 0, frame, depth));
    packet2_update(packet, draw_primitive_xyoffset(packet->next, 0, kGsCenter - kWidth / 2, kGsCenter - kHeight / 2));
    packet2_update(packet, draw_finish(packet->next));
    dma_channel_send_packet2(packet, DMA_CHANNEL_GIF, 1);
    dma_wait_fast();
    packet2_free(packet);
}

void clear_screen(packet2_t* packet, u32 frame)
{
    // A slow blue pulse, so a frozen picture is obvious.
    const u32 phase = frame % 120;
    const auto blue = static_cast<int>(0x30 + (phase < 60 ? phase : 120 - phase));
    packet2_reset(packet, 0);
    packet2_update(packet, draw_clear(packet->next, 0, kGsCenter - kWidth / 2, kGsCenter - kHeight / 2, kWidth, kHeight,
                                      0x20, 0x20, blue));
    packet2_update(packet, draw_finish(packet->next));
    dma_channel_send_packet2(packet, DMA_CHANNEL_GIF, 1);
    dma_wait_fast();
    draw_wait_finish();
}

// Sends the screen mapping and the batch to their VU1 addresses, then starts the program.
void draw_triangle(packet2_t* packet)
{
    packet2_reset(packet, 0);
    packet2_utils_vu_add_unpack_data(packet, vu::kScreenAddress, &s_screen, sizeof(s_screen) / 16, 0);
    packet2_utils_vu_add_unpack_data(packet, vu::kBatchAddress, &s_batch, sizeof(s_batch) / 16, 0);
    packet2_utils_vu_add_start_program(packet, 0);
    packet2_utils_vu_add_end_tag(packet);
    dma_channel_send_packet2(packet, DMA_CHANNEL_VIF1, 1);
    dma_channel_wait(DMA_CHANNEL_VIF1, 0);
}

void init_triangle()
{
    // [-1, 1] to the GS window: the screen's centre is at (2048, 2048).
    s_screen.scale = { static_cast<f32>(kWidth / 2), static_cast<f32>(-kHeight / 2), 0.0f, 0.0f };
    s_screen.offset = { static_cast<f32>(kGsCenter), static_cast<f32>(kGsCenter), 0.0f, 0.0f };

    // One Gouraud-shaded triangle: a GIF tag for three RGBAQ + XYZ2 vertices.
    const u64 prim = GS_SET_PRIM(PRIM_TRIANGLE, PRIM_SHADE_GOURAUD, DRAW_DISABLE, DRAW_DISABLE, DRAW_DISABLE,
                                 DRAW_DISABLE, PRIM_MAP_ST, 0, PRIM_UNFIXED);
    s_batch.head.count = 3;
    s_batch.head.tag.dw[0] = GIF_SET_TAG(3, 1, 1, prim, GIF_FLG_PACKED, 2);
    s_batch.head.tag.dw[1] = DRAW_RGBAQ_REGLIST;
    s_batch.vertices[0] = { { 255.0f, 0.0f, 0.0f, 128.0f }, { 0.0f, 0.8f, 0.0f, 0.0f } };
    s_batch.vertices[1] = { { 0.0f, 255.0f, 0.0f, 128.0f }, { 0.7f, -0.6f, 0.0f, 0.0f } };
    s_batch.vertices[2] = { { 0.0f, 0.0f, 255.0f, 128.0f }, { -0.7f, -0.6f, 0.0f, 0.0f } };
}

} // namespace

int run(u32 max_frames)
{
    start_embedded_module();

    dma_channel_initialize(DMA_CHANNEL_GIF, nullptr, 0);
    dma_channel_initialize(DMA_CHANNEL_VIF1, nullptr, 0);
    dma_channel_fast_waits(DMA_CHANNEL_GIF);

    framebuffer_t frame;
    zbuffer_t depth;
    init_gs(&frame, &depth);
    upload_vu_program();
    init_triangle();
    log::info(log::Channel::Gfx, "GS %dx%d PSMCT32, VU1 program HelloTriangle (%u instructions) uploaded", kWidth,
              kHeight, static_cast<u32>(vu::kInstructions)); // Generated constants are std::uint32_t
                                                             // (unsigned long on the EE).

    packet2_t* gif_packet = packet2_create(80, P2_TYPE_NORMAL, P2_MODE_NORMAL, 0);
    packet2_t* vif_packet = packet2_create(8, P2_TYPE_NORMAL, P2_MODE_CHAIN, 1);
    for (u32 frame_index = 0; max_frames == 0 || frame_index < max_frames; ++frame_index)
    {
        clear_screen(gif_packet, frame_index);
        draw_triangle(vif_packet);
        graph_wait_vsync();
        if (frame_index % 600 == 0)
        {
            log::info(log::Channel::Game, "frame %u", frame_index);
        }
    }
    packet2_free(vif_packet);
    packet2_free(gif_packet);
    return 0;
}

} // namespace hello_triangle
