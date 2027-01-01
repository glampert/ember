// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: device.cpp
// Brief: gfx::gs::Device. See device.hpp.
//
// Derived from doom3-bfg-ps2: src/ps2/renderer/gs.cpp (LayOutBuffers, CopyToDisplay, WaitVsync,
// the GIF/VIF1 claim at init) and capture.cpp (ReadRows, RecoverPipeline), and quake2-ps2:
// src/ps2/system/video_mode.cpp (DtvDisplay's BIOS offsets); libgraph's mode calls replaced by
// SetGsCrt and the registers written directly (docs/reuse.md).
// ================================================================================================

#include "ember/engine/ps2/gfx/gs/device.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/ps2/gfx/dma/chain.hpp"
#include "ember/engine/ps2/gfx/dma/channel.hpp"
#include "ember/engine/ps2/gfx/gs/pixels.hpp"
#include "ember/engine/ps2/gfx/reset.hpp"
#include "ember/engine/ps2/gfx/vif/vif.hpp"
#include "ember/engine/ps2/gfx/wait.hpp"
#include "ember/engine/ps2/sys/interrupt.hpp"
#include "ember/engine/ps2/sys/sync.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/time/time.hpp"

#include <ee_regs.h>   // R_EE_*: VIF1, GIF and DMAC register addresses
#include <kernel.h>    // SetGsCrt, GsGetIMR, GsPutIMR, _GetGsDxDyOffset
#include <rom0_info.h> // GetRomName
#include <syscallnr.h> // __NR__GetGsDxDyOffset

namespace ember::gfx::gs
{
namespace
{

// ------------------------------------------------------------------------------------------------
// Privileged registers

volatile u64* privileged(u32 address)
{
    return reinterpret_cast<volatile u64*>(address);
}

void write_privileged(u32 address, u64 value)
{
    *privileged(address) = value;
}

// ------------------------------------------------------------------------------------------------
// VBLANK: the vsync wait and the pipelined flip

struct Vblank
{
    sys::Semaphore semaphore;

    // A flip the next VBLANK applies (pipelined present). Written by main with the flag last;
    // the handler clears the flag once both registers are out.
    volatile u64 dispfb1 = 0;
    volatile u64 dispfb2 = 0;
    volatile bool flip_pending = false;
};

constinit static Vblank s_vblank;
constinit static sys::ps2::InterruptHandler s_vblank_handler;

#if EMBER_ENABLE_ASSERTS
// Several fields: no VBLANK in this long means the interrupt is lost, not late.
constexpr u32 kVblankWatchdogUs = 100'000;
#endif // EMBER_ENABLE_ASSERTS

void on_vblank(Vblank& vblank)
{
    if (vblank.flip_pending)
    {
        write_privileged(kDispfb1Address, vblank.dispfb1);
        write_privileged(kDispfb2Address, vblank.dispfb2);
        vblank.flip_pending = false;
    }

    vblank.semaphore.signal_from_interrupt(); // a signal already pending stays one (max 1)
}

void init_vblank_wait()
{
    s_vblank.flip_pending = false;
    if (!s_vblank.semaphore.init(0, 1, "vblank") ||
        !s_vblank_handler.install(sys::ps2::Intc::VblankStart, &on_vblank, s_vblank))
    {
        s_vblank.semaphore.shutdown();
        log::warning(log::Channel::Renderer, "No VBLANK interrupt; the vsync wait spins");
    }
}

void shutdown_vblank_wait()
{
    s_vblank_handler.uninstall();
    s_vblank.semaphore.shutdown();
    s_vblank.flip_pending = false;
}

// The vsync wait without the handler: CSR's VSINT, cleared first so the edge is a new one.
void spin_for_vsync()
{
    volatile u64* const csr = privileged(kCsrAddress);
    *csr = kCsrVsync;
    wait_until([csr] { return (*csr & kCsrVsync) != 0; }, "GS VSINT (the vsync wait without a handler)");
}

// ------------------------------------------------------------------------------------------------
// Packets

// The present copy (32/16), a clear, a frame's state: small PATH3 packets built here and sent at
// once, so one buffer serves them in turn.
constexpr u32 kPacketQwords = 128;
alignas(64) static Qword s_packet[kPacketQwords];

// An upload's chain: the transfer setup, an IMAGE tag and a REF per chunk, the flush.
constexpr u32 kUploadChainQwords = 48;
alignas(64) static Qword s_upload_chain[kUploadChainQwords];

// IMAGE tags move at most kMaxGifLoops qwords; chunks are whole 64-byte lines.
constexpr u32 kUploadChunkQwords = 0x4000;

void send_packet(std::span<const Qword> packet, const char* what)
{
    dma::send_normal(dma::Channel::Gif, packet);
    dma::wait(dma::Channel::Gif, what);
}

// Without a depth buffer ZBUF is masked (and TEST ALWAYS), so nothing reads or writes its page.
u64 depth_state(const VramLayout& layout, bool write)
{
    return zbuf(layout.depth_page, layout.depth, !write || !layout.has_depth);
}

u64 depth_test(const VramLayout& layout)
{
    return test({ .depth = layout.has_depth ? ZTest::GEqual : ZTest::Always });
}

} // namespace

// ------------------------------------------------------------------------------------------------
// Free functions

void wait_finish(const char* what)
{
    volatile u64* const csr = privileged(kCsrAddress);
    wait_until([csr] { return (*csr & kCsrFinish) != 0; }, what);
    *csr = kCsrFinish;
}

Standard console_standard()
{
    char rom_name[16] = {};
    GetRomName(rom_name);
    return rom_name[4] == 'E' ? Standard::Pal : Standard::Ntsc;
}

// ------------------------------------------------------------------------------------------------
// Device

bool Device::init(const DisplayMode& requested, Color background)
{
    EMBER_VERIFY_MSG(!m_initialized, "gs::Device initialized twice");

    DisplayMode mode = requested;
    if (mode.standard == Standard::Auto)
    {
        mode.standard = console_standard();
    }

    if (const char* why = validate(mode); why != nullptr)
    {
        log::error(log::Channel::Renderer, "Display mode rejected: %s", why);
        return false;
    }

    m_mode = mode;
    m_layout = plan_layout(mode);
    m_background = background;
    m_draw = m_layout.split_display ? 0 : 1;
    m_stats = {};

    // Claim every path into the GS: a CSR reset alone left a loader's state that blocked the first
    // PATH2 DIRECT on hardware (doom3-bfg-ps2), and a crash screen or launcher may have left them
    // wedged.
    reset_paths();

    m_previous_imr = GsGetIMR();
    write_privileged(kCsrAddress, kCsrReset);
    GsPutIMR(kImrAllMasked); // waits poll CSR: no handler may take FINISH or VSINT

    // The picture stays off while the mode changes and VRAM is cleared.
    write_privileged(kPmodeAddress,
                     pmode(false, false, MergeAlpha::Circuit1, OutputAlpha::Circuit1, BlendTarget::Circuit2, 0));

    const CrtMode crt = crt_mode(mode);
    SetGsCrt(crt.interlaced, crt.mode, crt.frame_mode);

    // The digital modes take the board's own offsets where the BIOS has the syscall (gsKit's
    // check).
    s32 bios_dx = 0;
    s32 bios_dy = 0;
    if (is_digital(mode) && GetSyscallHandler(__NR__GetGsDxDyOffset) != nullptr)
    {
        int dx = 0;
        int dy = 0;
        int dw = 0;
        int dh = 0;
        _GetGsDxDyOffset(crt.mode, &dx, &dy, &dw, &dh);
        bios_dx = dx;
        bios_dy = dy;
    }

    const DisplayTiming timing = display_timing(mode, bios_dx, bios_dy);
    if (timing.set_smode2)
    {
        write_privileged(kSmode2Address, timing.smode2); // 1080i: FRAME mode, which SetGsCrt leaves at FIELD
    }
    write_privileged(kDisplay1Address, timing.display1);
    write_privileged(kDisplay2Address, timing.display2);

    // The margins outside the picture: a 64-bit store to the physical address (gs-renderer.md).
    write_privileged(kBgcolorAddress, bgcolor(0, 0, 0));

    m_initialized = true;
    clear_all_buffers(background);

    if (m_layout.split_display)
    {
        set_display_buffer(m_layout.display_page, m_layout.display);
    }
    else
    {
        set_display_buffer(m_layout.draw_page[1 - m_draw], m_layout.display);
    }

    write_privileged(kPmodeAddress, timing.pmode);
    init_vblank_wait();

    log::info(log::Channel::Renderer, "GS %s %ux%u%s %s, depth %s: %u fixed pages, textures from block %u",
              output_name(mode), m_layout.width, visible_lines(mode),
              mode.output == Output::Interlaced ? (mode.interlace == Interlace::Field ? " FIELD" : " FRAME") : "",
              frame_format_name(mode.frame_format),
              !m_layout.has_depth          ? "none"
              : m_layout.depth == Psm::Z32 ? "Z32"
              : m_layout.depth == Psm::Z16 ? "Z16"
                                           : "Z16S",
              m_layout.fixed_pages, m_layout.texture_begin_block);
    return true;
}

void Device::shutdown()
{
    if (!m_initialized)
    {
        return;
    }

    dma::wait(dma::Channel::Gif, "GIF DMA (the GS shutdown)");
    dma::wait(dma::Channel::Vif1, "VIF1 DMA (the GS shutdown)");
    shutdown_vblank_wait();
    GsPutIMR(m_previous_imr);
    m_initialized = false;
}

bool Device::restart(const DisplayMode& mode)
{
    const Color background = m_background;
    shutdown();
    return init(mode, background);
}

void Device::set_display_buffer(u32 page, Psm psm)
{
    const DisplayBuffers buffers = display_buffers(m_mode, page, psm);
    write_privileged(kDispfb1Address, buffers.dispfb1);
    write_privileged(kDispfb2Address, buffers.dispfb2);
}

void Device::write_frame_state(GifWriter& writer, Target target) const
{
    EMBER_ASSERT(m_initialized);

    u32 page = m_layout.draw_page[m_draw];
    Psm psm = m_layout.draw;
    bool depth = true;
    if (target == Target::Displayed)
    {
        page = m_layout.split_display ? m_layout.display_page : m_layout.draw_page[1 - m_draw];
        psm = m_layout.display;
        depth = false; // what is on screen is drawn over, never depth tested
    }

    const u32 width_64 = m_layout.width / 64;
    const bool dither = is_16_bit(psm);

    writer.set(Reg::Frame, frame(page, width_64, psm, 0));
    writer.set(Reg::Zbuf, depth_state(m_layout, depth));
    writer.set(Reg::XyOffset, xyoffset(to_fixed_12_4(origin_x()), to_fixed_12_4(origin_y())));
    writer.set(Reg::Scissor, scissor(0, m_layout.width - 1, 0, m_layout.height - 1));
    writer.set(Reg::Test, depth ? depth_test(m_layout) : test({ .depth = ZTest::Always }));
    writer.set(Reg::Alpha, kAlphaStraight);
    writer.set(Reg::Dimx, dimx(kDitherMatrix));
    writer.set(Reg::Dthe, dthe(dither));
    writer.set(Reg::ColClamp, colclamp(true));
    writer.set(Reg::PrModeCont, prmodecont(true));
    writer.set(Reg::Texa, texa(0, false, 0x80));
}

u64 Device::depth_register(bool write) const
{
    return depth_state(m_layout, write);
}

u64 Device::depth_test_register() const
{
    return depth_test(m_layout);
}

void Device::write_clear(GifWriter& writer, Color color) const
{
    const u32 x0 = to_fixed_12_4(origin_x());
    const u32 y0 = to_fixed_12_4(origin_y());
    const u32 x1 = to_fixed_12_4(origin_x() + m_layout.width);
    const u32 y1 = to_fixed_12_4(origin_y() + m_layout.height);

    writer.set(Reg::Test, test({ .depth = ZTest::Always }));
    writer.set(Reg::Prim, prim({ .type = PrimType::Sprite }));
    writer.set(Reg::Rgbaq, rgbaq(color.r, color.g, color.b, color.a));
    writer.set(Reg::Xyz2, xyz(x0, y0, 0));
    writer.set(Reg::Xyz2, xyz(x1, y1, 0));
    writer.set(Reg::Test, depth_test(m_layout));
}

void Device::clear_all_buffers(Color color)
{
    // Every colour buffer, each as the draw target in turn; depth with the first.
    const u32 draw = m_draw;
    const u32 count = m_layout.split_display ? 1u : 2u;

    for (u32 i = 0; i < count; ++i)
    {
        m_draw = i;
        GifWriter writer{ s_packet };
        writer.begin_ad();
        write_frame_state(writer, Target::Draw);
        write_clear(writer, color);
        writer.set(Reg::Finish, finish());
        writer.end_ad();
        send_packet(writer.written().first(writer.finish()), "GIF DMA (a buffer clear)");
        wait_finish("GS FINISH (a buffer clear)");
    }
    m_draw = draw;

    if (m_layout.split_display)
    {
        GifWriter writer{ s_packet };
        writer.begin_ad();
        write_frame_state(writer, Target::Displayed);
        write_clear(writer, color);
        writer.set(Reg::Finish, finish());
        writer.end_ad();
        send_packet(writer.written().first(writer.finish()), "GIF DMA (the display buffer clear)");
        wait_finish("GS FINISH (the display buffer clear)");
    }
}

void Device::upload_image(std::span<const Qword> pixels, u32 block, u32 width_64, Psm psm, u32 width, u32 height)
{
    EMBER_ASSERT(m_initialized && !pixels.empty());

    dma::ChainBuilder chain{ s_upload_chain };

    chain.open_cnt();
    {
        GifWriter writer{ chain.append(6) };
        writer.begin_ad();
        writer.set(Reg::BitBltBuf, bitbltbuf(0, 0, psm, block, width_64, psm));
        writer.set(Reg::TrxPos, trxpos(0, 0, 0, 0));
        writer.set(Reg::TrxReg, trxreg(width, height));
        writer.set(Reg::TrxDir, trxdir(TransferDir::HostToLocal));
        writer.end_ad();
        writer.tag(image_tag(0, false)); // patched below with the first chunk
    }
    chain.close_cnt();

    // Each chunk: an IMAGE tag (in a CNT of its own after the first) and a REF to the pixels.
    const u32 total = static_cast<u32>(pixels.size());
    u32 done = 0;
    Qword* tag = &s_upload_chain[chain.used() - 1];
    while (done < total)
    {
        const u32 count = total - done < kUploadChunkQwords ? total - done : kUploadChunkQwords;
        if (done > 0)
        {
            chain.open_cnt();
            tag = chain.append(1).data();
            chain.close_cnt();
        }

        const GifTag image = image_tag(count, false);
        tag->dw[0] = image.lo;
        tag->dw[1] = image.hi;
        chain.ref(&pixels[done], count);
        done += count;
    }

    chain.open_cnt();
    {
        GifWriter writer{ chain.append(2) };
        writer.begin_ad();
        writer.set(Reg::TexFlush, texflush());
        writer.end_ad();
        writer.finish(); // EOP on the flush: the last tag of the packet
    }
    chain.close_cnt();
    chain.end();

    // The pixels are REF'd: written back here, the chain by send_chain.
    sys::write_back(pixels);

    dma::send_chain(dma::Channel::Gif, chain.written());
    dma::wait(dma::Channel::Gif, "GIF DMA (an image upload)");
}

void Device::wait_vsync()
{
    EMBER_ASSERT(m_initialized);
    const u32 start = time::cycles();

    if (!s_vblank_handler.installed())
    {
        spin_for_vsync();
    }
    else
    {
        // A signal left from an earlier field would end the wait at once.
        while (s_vblank.semaphore.try_wait())
        {
        }

#if EMBER_ENABLE_ASSERTS
        if (!s_vblank.semaphore.wait_for(kVblankWatchdogUs)) [[unlikely]]
        {
            fatal_error("renderer: no VBLANK interrupt for %u ms", kVblankWatchdogUs / 1000);
        }
#else  // EMBER_ENABLE_ASSERTS
        s_vblank.semaphore.wait();
#endif // EMBER_ENABLE_ASSERTS
    }

    m_stats.vsync_cycles += time::cycles() - start;
    ++m_stats.vsyncs;
}

void Device::begin_frame()
{
    EMBER_ASSERT(m_initialized);
    while (s_vblank.flip_pending)
    {
        wait_vsync();
    }
}

u32 Device::finish_drawing()
{
    EMBER_ASSERT(m_initialized);

    const u32 drawn = m_draw;
    if (!m_layout.split_display)
    {
        m_draw = 1 - m_draw;
    }
    return drawn;
}

void Device::show(u32 buffer)
{
    EMBER_ASSERT(m_initialized && buffer < 2);
    ++m_stats.presents;

    // Any field: a frame that took one field shows at 60/50 fps.
    wait_vsync();

    if (m_layout.split_display)
    {
        copy_to_display(); // 32/16: the one draw buffer into the display buffer
        return;
    }

    // Both circuits are repointed (gs-renderer.md: one left behind blends two frames).
    set_display_buffer(m_layout.draw_page[buffer], m_layout.display);
}

void Device::present(PresentMode mode)
{
    EMBER_ASSERT(m_initialized);

    if (m_layout.split_display || mode == PresentMode::Immediate || !s_vblank_handler.installed())
    {
        // 32/16's copy needs a kick, never made from the handler.
        show(finish_drawing());
        return;
    }

    // Pipelined: the VBLANK handler flips; begin_frame waits for it.
    ++m_stats.presents;
    const u32 shown = m_draw;
    m_draw = 1 - m_draw;

    const DisplayBuffers buffers = display_buffers(m_mode, m_layout.draw_page[shown], m_layout.display);
    s_vblank.dispfb1 = buffers.dispfb1;
    s_vblank.dispfb2 = buffers.dispfb2;
    sys::sync_l();
    s_vblank.flip_pending = true;
}

// The 32/16 present: textured sprites copy the PSMCT32 draw buffer texel for texel into the
// PSMCT16S display buffer with dithering, in 64-pixel columns that keep the texture cache on one
// page column. The UVs sit half a texel in, so each pixel centre samples its own texel. The next
// frame's state is written at its start, so nothing here needs restoring.
void Device::copy_to_display()
{
    const u32 width_64 = m_layout.width / 64;
    const u32 ox = origin_x();
    const u32 oy = origin_y();

    GifWriter writer{ s_packet };
    writer.begin_ad();
    writer.set(Reg::TexFlush, texflush());
    writer.set(Reg::Frame, frame(m_layout.display_page, width_64, m_layout.display, 0));
    writer.set(Reg::Zbuf, depth_state(m_layout, false));
    writer.set(Reg::XyOffset, xyoffset(to_fixed_12_4(ox), to_fixed_12_4(oy)));
    writer.set(Reg::Scissor, scissor(0, m_layout.width - 1, 0, m_layout.height - 1));
    writer.set(Reg::Test, test({ .depth = ZTest::Always }));
    writer.set(Reg::Tex0, tex0({ .block = m_layout.draw_page[0] * kBlocksPerPage,
                                 .width_64 = width_64,
                                 .psm = m_layout.draw,
                                 .width_log2 = 10,
                                 .height_log2 = 9,
                                 .rgba = false,
                                 .function = TexFunction::Decal }));
    writer.set(Reg::Tex1, tex1({ .fixed_lod = true }));
    writer.set(Reg::Clamp, clamp(Wrap::Clamp, Wrap::Clamp));
    writer.set(Reg::Dimx, dimx(kDitherMatrix));
    writer.set(Reg::Dthe, dthe(true));
    writer.set(Reg::Prim, prim({ .type = PrimType::Sprite, .textured = true, .coords = TexCoords::Uv }));
    writer.set(Reg::Rgbaq, rgbaq(0x80, 0x80, 0x80, 0x80));

    for (u32 x = 0; x < m_layout.width; x += 64)
    {
        writer.set(Reg::Uv, uv(x * 16 + 8, 8));
        writer.set(Reg::Xyz2, xyz(to_fixed_12_4(ox + x), to_fixed_12_4(oy), 0));
        writer.set(Reg::Uv, uv((x + 64) * 16 + 8, m_layout.height * 16 + 8));
        writer.set(Reg::Xyz2, xyz(to_fixed_12_4(ox + x + 64), to_fixed_12_4(oy + m_layout.height), 0));
    }

    writer.set(Reg::Dthe, dthe(false));
    writer.set(Reg::Finish, finish());
    writer.end_ad();

    send_packet(writer.written().first(writer.finish()), "GIF DMA (the 32/16 display copy)");
    wait_finish("GS FINISH (the 32/16 display copy)");
}

// ------------------------------------------------------------------------------------------------
// VRAM capture (gs-renderer.md, VRAM readback)

namespace
{

// VIF1_STAT.FDR (the FIFO's direction: VIF1 to memory) and FQC (the qwords in the FIFO);
// GIF_STAT.M3P (PATH3 masked by VIF1).
constexpr u32 kVifStatFdr = 1u << 23;
constexpr u32 kVifStatFqc = 0x1Fu << 24;
constexpr u32 kGifStatM3p = 1u << 1;

// The rows read in one transfer: 64 lines of a 640-wide PSMCT32 buffer are 10,240 qwords (a
// transfer moves at most 65,535).
constexpr u32 kBandRows = 64;

// A step that takes longer than this failed: the whole transfer takes milliseconds.
constexpr u32 kCaptureTimeoutCycles = time::kCyclesPerSecond / 2;

alignas(64) static Qword s_request[8];
alignas(64) static Qword s_unmask[1];

// Puts VIF1, the GIF and the bus back as they were after a failed step: nothing else is in flight
// during a capture, so the half-finished request is discarded rather than left to turn the bus
// around later.
EMBER_COLD_FN void recover_capture(u64 imr)
{
    const u32 dma_enable = *R_EE_D_ENABLER;
    *R_EE_D_ENABLEW = dma_enable | (1u << 16);
    *R_EE_D1_CHCR = 0;
    *R_EE_D1_QWC = 0;
    *R_EE_D_ENABLEW = dma_enable;

    *R_EE_VIF1_FBRST = 1;
    *R_EE_GIF_CTRL = 1;
    *R_EE_VIF1_STAT = 0;
    write_privileged(kBusDirAddress, busdir(false));
    write_privileged(kCsrAddress, kCsrFinish);
    GsPutIMR(imr);
}

EMBER_COLD_FN bool read_rect(u32 block, u32 buffer_width, Psm psm, u32 x, u32 y, u32 width, u32 rows,
                             std::span<Qword> band)
{
    const u64 imr = GsGetIMR();

    // NOP, MSKPATH3, FLUSHA and a DIRECT of the transfer's setup: BITBLTBUF names the source,
    // FINISH marks the drawing before it done, TRXDIR 1 starts the GS's output.
    Qword* const q = s_request;
    q[0].sw[0] = vif::kNop;
    q[0].sw[1] = vif::mskpath3(true);
    q[0].sw[2] = vif::kFlushA;
    q[0].sw[3] = vif::direct(6);
    {
        GifWriter writer{ std::span<Qword>{ &q[1], 6 } };
        writer.begin_ad();
        writer.set(Reg::BitBltBuf, bitbltbuf(block, buffer_width, psm, 0, 0, psm));
        writer.set(Reg::TrxPos, trxpos(x, y, 0, 0));
        writer.set(Reg::TrxReg, trxreg(width, rows));
        writer.set(Reg::Finish, finish());
        writer.set(Reg::TrxDir, trxdir(TransferDir::LocalToHost));
        writer.end_ad();
        writer.finish();
    }

    s_unmask[0].sw[0] = vif::mskpath3(false);
    s_unmask[0].sw[1] = vif::kNop;
    s_unmask[0].sw[2] = vif::kNop;
    s_unmask[0].sw[3] = vif::kNop;

    GsPutIMR(imr | kImrFinish);
    write_privileged(kCsrAddress, kCsrFinish);

    volatile u64* const csr = privileged(kCsrAddress);
    dma::send_normal(dma::Channel::Vif1, std::span<const Qword>{ s_request, 7 });
    const bool requested = wait_until_for([] { return !dma::busy(dma::Channel::Vif1); }, kCaptureTimeoutCycles) &&
                           wait_until_for([csr] { return (*csr & kCsrFinish) != 0; }, kCaptureTimeoutCycles) &&
                           wait_until_for([] { return (*R_EE_VIF1_STAT & kVifStatFqc) == 0; }, kCaptureTimeoutCycles);
    if (!requested) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "VRAM capture: the transfer request stalled (VIF1_STAT %08x GIF_STAT %08x)",
                   *R_EE_VIF1_STAT, *R_EE_GIF_STAT);
        recover_capture(imr);
        return false;
    }

    // Turn VIF1's FIFO and the GS bus around, then take the band.
    *R_EE_VIF1_STAT = kVifStatFdr;
    write_privileged(kBusDirAddress, busdir(true));
    sys::sync_l();

    // The rectangle is whole 64-byte lines, as the receive needs (rows of 640 pixels are).
    const u32 bytes = width * rows * bits_per_pixel(psm) / 8;
    EMBER_ASSERT(bytes % 64 == 0 && bytes / 16 <= band.size());
    const std::span<Qword> target = band.first(bytes / 16);
    dma::receive_vif1(target);
    if (!wait_until_for([] { return !dma::busy(dma::Channel::Vif1); }, kCaptureTimeoutCycles)) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "VRAM capture: the readback stalled (D1_QWC %u)", *R_EE_D1_QWC);
        recover_capture(imr);
        return false;
    }

    sys::invalidate_dcache(target);

    *R_EE_VIF1_STAT = 0;
    write_privileged(kBusDirAddress, busdir(false));
    write_privileged(kCsrAddress, kCsrFinish);
    sys::sync_l();

    dma::send_normal(dma::Channel::Vif1, s_unmask);
    const bool restored = wait_until_for([] { return !dma::busy(dma::Channel::Vif1); }, kCaptureTimeoutCycles) &&
                          wait_until_for([] { return (*R_EE_GIF_STAT & kGifStatM3p) == 0; }, kCaptureTimeoutCycles) &&
                          wait_until_for([] { return (*R_EE_VIF1_STAT & kVifStatFqc) == 0; }, kCaptureTimeoutCycles);
    if (!restored) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "VRAM capture: PATH3 did not unmask (GIF_STAT %08x)", *R_EE_GIF_STAT);
        recover_capture(imr);
        return false;
    }

    GsPutIMR(imr);
    return true;
}

// A readback needs the path to itself: no DMA on VIF1 or the GIF, an empty FIFO, PATH3 unmasked.
EMBER_COLD_FN bool path_idle()
{
    if (dma::busy(dma::Channel::Gif) || dma::busy(dma::Channel::Vif1) ||
        (*R_EE_VIF1_STAT & (kVifStatFdr | kVifStatFqc)) != 0 || (*R_EE_GIF_STAT & kGifStatM3p) != 0)
    {
        log::error(log::Channel::Renderer,
                   "VRAM readback needs an idle path (D1/D2 busy, VIF1 FIFO not empty or PATH3 masked)");
        return false;
    }
    return true;
}

} // namespace

EMBER_COLD_FN bool Device::read_vram(u32 block, u32 buffer_width, Psm psm, u32 x, u32 y, u32 width, u32 height,
                                     std::span<Qword> out)
{
    EMBER_VERIFY(m_initialized);
    const u32 bytes = width * height * bits_per_pixel(psm) / 8;
    EMBER_VERIFY_MSG(bytes % 64 == 0 && bytes / 16 <= 65535 && out.size() >= bytes / 16 &&
                         (reinterpret_cast<usize>(out.data()) & 63) == 0,
                     "VRAM readback: %ux%u of PSM %u is not whole 64-byte lines in one transfer", width, height,
                     static_cast<u32>(psm));

    return path_idle() && read_rect(block, buffer_width, psm, x, y, width, height, out);
}

EMBER_COLD_FN bool Device::capture(Target target, std::span<u8> rgb)
{
    EMBER_VERIFY(m_initialized);
    EMBER_VERIFY(rgb.size() >= static_cast<usize>(m_layout.width) * m_layout.height * 3);

    if (!path_idle())
    {
        return false;
    }

    u32 page = m_layout.draw_page[m_draw];
    Psm psm = m_layout.draw;
    if (target == Target::Displayed)
    {
        page = m_layout.split_display ? m_layout.display_page : m_layout.draw_page[1 - m_draw];
        psm = m_layout.display;
    }

    const u32 width = m_layout.width;
    const u32 row_bytes = width * bytes_per_pixel(psm);
    const u32 band_qwords = (row_bytes * kBandRows + 63) / 64 * 4;
    mem::UniquePtr<Qword[]> band = mem::make_unique<Qword[]>(mem::Tag::Debug, band_qwords, mem::Alignment::Align64);

    for (u32 y = 0; y < m_layout.height; y += kBandRows)
    {
        const u32 rows = m_layout.height - y < kBandRows ? m_layout.height - y : kBandRows;
        const std::span<Qword> qwords{ band.get(), band_qwords };
        if (!read_rect(page * kBlocksPerPage, width / 64, psm, 0, y, width, rows, qwords))
        {
            return false;
        }

        const std::span<const u8> bytes{ static_cast<const u8*>(static_cast<const void*>(band.get())),
                                         row_bytes * rows };
        pixels_to_rgb8(psm, bytes, rgb.subspan(static_cast<usize>(y) * width * 3), width * rows);
    }

    return true;
}

} // namespace ember::gfx::gs
