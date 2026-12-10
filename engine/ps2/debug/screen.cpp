// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: screen.cpp
// Brief: The debug screen on the EE (engine/debug/screen.hpp, EMBER_ENABLE_DEBUG_SCREEN).
//
// Derived from quake2-ps2: src/ps2/debug/scr_print.cpp (its rewrite of ps2sdk's ee/debug
// scr_printf.c) and doom3-bfg-ps2: src/ps2/debug/scr_print.cpp (the GS path reset, the console's
// own TV standard). How it works:
//   - begin() takes the GS over and points it at a private frame buffer at the start of VRAM; every
//     glyph then goes up as a HOST->LOCAL transfer pushed by hand down DMA channel 2 (the GIF's).
//     No libgraph, libdraw, display list or VU code: what a crash screen needs once the renderer
//     has failed. The renderer must not present afterwards.
//   - A fatal error can land while the renderer's chain is in flight, or because it wedged (a VU1
//     program that never ends, a GIF packet that never reaches EOP); the GIF then never grants
//     PATH3 and the first wait spins on a blank screen. So begin() resets every path into the GS
//     first, in libgs's GsResetPath order (ps2-platform.md, fatal paths). Only a console shows it.
//   - Transfers are not clipped by the scissor and wrap in VRAM past the buffer's width, so the
//     character grid is checked before every glyph (gs-renderer.md).
// ================================================================================================

#include "ember/engine/debug/screen.hpp"

#include "ember/engine/ps2/debug/font.hpp"

#include <draw_tests.h> // ZTEST_METHOD_*
#include <ee_regs.h>    // R_EE_*: the GS privileged and DMAC registers
#include <gif_tags.h>   // GIF_SET_TAG, GIF_REG_AD, GIF_FLG_*, GIF_PRIM_*
#include <gs_gp.h>      // GS_REG_* and GS_SET_*
#include <gs_psm.h>     // GS_PSM_*
#include <kernel.h>     // SetGsCrt, GsPutIMR, UNCACHED_SEG
#include <rom0_info.h>  // GetRomName

#include <cstdarg>
#include <cstdio>

#if EMBER_ENABLE_DEBUG_SCREEN

namespace ember::debug::screen
{
namespace
{

// ------------------------------------------------------------------------------------------------
// The video mode and frame buffer the screen sets up for itself

constexpr u32 kGlyphSize = detail::kFontGlyphSize;

// The private frame buffer. The scissor, the clearing sprite, the FRAME and BITBLTBUF widths and
// the character grid all follow from these; FRAME, DISPFB and BITBLTBUF take widths in 64 pixels.
constexpr u32 kFrameBufferWidth = 640;
constexpr u32 kFrameBufferHeight = 224;
constexpr u32 kFrameBufferWidthIn64s = kFrameBufferWidth / 64;

// Characters sit in cells of kGlyphSize + 2 pixels.
constexpr u32 kCellSize = kGlyphSize + 2;
static_assert(kColumns == kFrameBufferWidth / kCellSize, "the grid must match the buffer's width");
static_assert(kRows == kFrameBufferHeight / kCellSize, "the grid must match the buffer's height");

// VRAM pages of 8 KiB. The buffer takes 640 x 224 x 4 bytes, 70 pages from page 0. The depth
// buffer sits far past it: nothing is depth tested, but ZBUF_1 must still be valid.
constexpr u32 kFrameBufferBasePage = 0;
constexpr u32 kZBufferBasePage = 140;

// XYOFFSET_1 puts the drawing window's corner inside the GS's 4096 x 4096 space (the spot is the
// SDK debug screen's); every vertex is biased by it. Both are 12.4 fixed point.
constexpr u32 kDrawOriginX = 1728;
constexpr u32 kDrawOriginY = 1936;

constexpr u32 to_fixed_12_4(u32 pixels)
{
    return pixels * 16;
}

// SetGsCrt's mode and libgraph's picture origin for each interlaced standard (graph_mode.c), so the
// text sits where a game's picture does. In FIELD mode each field's lines land on alternate raster
// lines: the origin doubles, less the first line, as graph_set_screen computes it.
struct StandardDisplay
{
    s16 crt_mode;
    u32 display_x;
    u32 display_y;
};

constexpr StandardDisplay kNtscDisplay = { 2, 652, (26 - 1) * 2 };
constexpr StandardDisplay kPalDisplay = { 3, 680, (37 - 1) * 2 };

// The GS DISPLAY register: DX, DY, MAGH and MAGV (less one), then DW and DH (less one).
constexpr u64 make_display(u32 dx, u32 dy, u32 magh, u32 magv, u32 dw, u32 dh)
{
    return static_cast<u64>(dx & 0xFFFu) | (static_cast<u64>(dy & 0x7FFu) << 12) |
           (static_cast<u64>(magh & 0xFu) << 23) | (static_cast<u64>(magv & 0x3u) << 27) |
           (static_cast<u64>(dw & 0xFFFu) << 32) | (static_cast<u64>(dh & 0x7FFu) << 44);
}

static_assert(make_display(636, 50, 3, 1, 2559, 447) == 0x001BF9FF0983227Cull,
              "make_display must pack the SDK debug screen's value");

// ------------------------------------------------------------------------------------------------
// GIF packets
//
// A GIF tag is one qword: NLOOP, EOP, FLG and NREG in the low 64 bits, the register list in the
// high 64. In PACKED mode with one A+D descriptor, each of the NLOOP qwords after it writes one
// register.

struct GifRegWrite
{
    u64 data;
    u64 address;
};

constexpr u32 kSetupRegCount = 14;
constexpr u32 kGlyphRegCount = 4;

// Sent once by begin(): the whole drawing environment, then one black sprite over the whole buffer
// to clear whatever was on screen.
struct SetupPacket
{
    u64 gif_tag;
    u64 gif_tag_regs;
    GifRegWrite regs[kSetupRegCount];
};

// One 8x8 glyph expanded to 32 bits: 256 bytes, 16 qwords.
constexpr u32 kGlyphPixelQwords = (kGlyphSize * kGlyphSize * sizeof(u32)) / 16;

// Sent before every glyph: a HOST->LOCAL transfer of one 8x8 block to the glyph's cell, then an
// IMAGE mode tag the pixel qwords DMA'd right behind it fill.
struct GlyphPacket
{
    u64 gif_tag;
    u64 gif_tag_regs;
    GifRegWrite bitbltbuf;   // the destination: our frame buffer
    GifRegWrite trxpos;      // the destination corner, patched per glyph
    GifRegWrite trxreg;      // the transfer's size, one glyph
    GifRegWrite trxdir;      // the direction; writing it starts the transfer
    u64 pixels_gif_tag;      // the IMAGE tag for the pixel qwords that follow
    u64 pixels_gif_tag_regs; // its descriptor half, unused in IMAGE mode
};

static_assert(sizeof(SetupPacket) % 16 == 0, "GIF packets are whole qwords");
static_assert(sizeof(GlyphPacket) % 16 == 0, "GIF packets are whole qwords");

constexpr u32 kSetupPacketQwords = sizeof(SetupPacket) / 16;
constexpr u32 kGlyphPacketQwords = sizeof(GlyphPacket) / 16;

// ------------------------------------------------------------------------------------------------
// State

static bool s_begun = false;
static u32 s_column = 0;
static u32 s_row = 0;
static u32 s_text_color = 0xFFFFFFFFu; // GS 0xAABBGGRR: white
static u32 s_background = 0x00000000u; // black

// Never patched, so it lives in read-only memory.
alignas(16) static const SetupPacket s_setup_packet = {
    GIF_SET_TAG(kSetupRegCount, /* EOP = */ 1, 0, 0, GIF_FLG_PACKED, /* NREG = */ 1),
    GIF_REG_AD,
    {
        // Our 32-bit buffer at the very start of VRAM, no write mask.
        { GS_SET_FRAME(kFrameBufferBasePage, kFrameBufferWidthIn64s, GS_PSM_32, 0), GS_REG_FRAME_1 },
        { GS_SET_ZBUF(kZBufferBasePage, GS_PSMZ_32, /* ZMSK = */ 0), GS_REG_ZBUF_1 },

        // The window inside the drawing space, everything clipped to it.
        { GS_SET_XYOFFSET(to_fixed_12_4(kDrawOriginX), to_fixed_12_4(kDrawOriginY)), GS_REG_XYOFFSET_1 },
        { GS_SET_SCISSOR(0, kFrameBufferWidth - 1, 0, kFrameBufferHeight - 1), GS_REG_SCISSOR_1 },

        { GS_SET_PRMODECONT(1), GS_REG_PRMODECONT }, // primitive state from PRIM, not PRMODE
        { GS_SET_COLCLAMP(1), GS_REG_COLCLAMP },     // clamp, don't wrap
        { GS_SET_DTHE(0), GS_REG_DTHE },             // no dithering

        // ZTE must stay 1 (the GS cannot turn depth testing off), so the method is what changes:
        // GREATER at rest, ALLPASS for the clearing sprite over a never-cleared depth buffer.
        { GS_SET_TEST(0, 0, 0, 0, 0, 0, /* ZTE = */ 1, ZTEST_METHOD_GREATER), GS_REG_TEST_1 },
        { GS_SET_TEST(0, 0, 0, 0, 0, 0, /* ZTE = */ 1, ZTEST_METHOD_ALLPASS), GS_REG_TEST_1 },

        // One opaque black sprite over the whole buffer, its corners biased by the origin.
        { GS_SET_PRIM(GIF_PRIM_SPRITE, 0, 0, 0, 0, 0, 0, 0, 0), GS_REG_PRIM },
        { GS_SET_RGBAQ(0, 0, 0, 0, /* Q = 1.0f */ 0x3F800000), GS_REG_RGBAQ },
        { GS_SET_XYZ(to_fixed_12_4(kDrawOriginX), to_fixed_12_4(kDrawOriginY), 0), GS_REG_XYZ2 },
        { GS_SET_XYZ(to_fixed_12_4(kDrawOriginX + kFrameBufferWidth), to_fixed_12_4(kDrawOriginY + kFrameBufferHeight),
                     0),
          GS_REG_XYZ2 },

        // The depth test as it was before the clear.
        { GS_SET_TEST(0, 0, 0, 0, 0, 0, /* ZTE = */ 1, ZTEST_METHOD_GREATER), GS_REG_TEST_1 },
    }
};

// Patched in place, through the uncached segment, for every glyph.
alignas(16) static GlyphPacket s_glyph_packet = {
    GIF_SET_TAG(kGlyphRegCount, /* EOP = */ 0, 0, 0, GIF_FLG_PACKED, /* NREG = */ 1),
    GIF_REG_AD,
    { GS_SET_BITBLTBUF(0, 0, 0, kFrameBufferBasePage, kFrameBufferWidthIn64s, GS_PSM_32), GS_REG_BITBLTBUF },
    { GS_SET_TRXPOS(0, 0, /* DSAX = */ 0, /* DSAY = */ 0, 0), GS_REG_TRXPOS },
    { GS_SET_TRXREG(kGlyphSize, kGlyphSize), GS_REG_TRXREG },
    { GS_SET_TRXDIR(/* HOST -> LOCAL */ 0), GS_REG_TRXDIR },
    // EOP ends PATH3's packet with each glyph: an open packet keeps the GIF on PATH3 (GIF_STAT
    // APATH 3), which a renderer starting afterwards would find before it resets the GIF.
    GIF_SET_TAG(kGlyphPixelQwords, /* EOP = */ 1, 0, 0, GIF_FLG_IMAGE, /* NREG = */ 0),
    0,
};

// One glyph expanded from the 1-bit font to 32-bit pixels, DMA'd right behind s_glyph_packet.
alignas(16) static u32 s_glyph_pixels[kGlyphSize * kGlyphSize];

// Static, to keep a crash path's stack small.
static char s_text[2048];

// ------------------------------------------------------------------------------------------------
// GS and DMAC plumbing

// Dn_CHCR (the DMAC chapter of the EE User's Manual).
constexpr u32 kDmaChcrDirFromMemory = 1u << 0; // DIR: 1 from memory
constexpr u32 kDmaChcrStart = 1u << 8;         // STR: set to start, cleared when done

// D_CTRL.DMAE: the global enable. D_ENABLER/D_ENABLEW.CPND: suspend every channel.
constexpr u32 kDmaCtrlEnable = 1u << 0;
constexpr u32 kDmaEnableSuspend = 1u << 16;

// VIF1_FBRST.RST, GIF_CTRL.RST, and VU1's reset in VU0 control register 28 (FBRST).
constexpr u32 kVif1FbrstReset = 1u << 0;
constexpr u32 kGifCtrlReset = 1u << 0;
constexpr u32 kVuFbrstResetVu1 = 1u << 9;

// COP0 Status.CU2: COP2 (VU0 macro mode) instructions usable.
constexpr u32 kCop0StatusCu2 = 1u << 30;

// D_STAT status bits of every channel but SIF0/1/2 (bits 5-7), which the IOP RPC layer owns, plus
// the stall, MFIFO-empty and bus-error bits.
constexpr u32 kDmaStatNonSifBits = 0xFF1Fu;

// D2_SADR, which has no R_EE_ macro but which Sony's DMAC init and the SDK debug screen both write.
constexpr u32 kD2SadrAddress = 0x1000A080u;

// Soft-resets the GS and programs the CRT controller.
void reset_gs(s16 interlace, s16 video_mode, s16 field_mode)
{
    *R_EE_GS_CSR = 0x200; // CSR.RESET
    GsPutIMR(0xFF00);     // every GS interrupt masked: this polls
    SetGsCrt(interlace, video_mode, field_mode);
}

// Read circuit 2 shows our buffer over the visible raster, at the standard's picture origin.
void set_video_mode(const StandardDisplay& display)
{
    // EN2 only; the output alpha from ALP (0xFF), not the buffer.
    *R_EE_GS_PMODE = 0xFF62;

    // INT 1, FFMD 0 (FIELD: each field reads every other line), over SetGsCrt's FRAME.
    *R_EE_GS_SMODE2 = 1;

    // FBP 0, FBW 10 (640), PSMCT32.
    *R_EE_GS_DISPFB2 = 0x1400;

    // MAGH 4x and MAGV 2x stretch 640 x 224 over DW 2560 and DH 448: all of NTSC's lines, PAL's
    // top 448 of 512.
    *R_EE_GS_DISPLAY2 = make_display(display.display_x, display.display_y, 3, 1, 2559, 447);
}

// Frees every path into the GS before the screen takes PATH3, in libgs's GsResetPath order
// (ee/libgs/src/ResetPath.s): VIF1, VU1, then the GIF, each after what feeds it, and the DMA
// channels first for the same reason.
void reset_graphics_paths()
{
    // Stop the VIF1 chain and any GIF transfer: the rest of an interrupted upload would reach the
    // reset GIF as tags. A running channel stops only with the DMAC suspended.
    const u32 dma_enable = *R_EE_D_ENABLER;
    *R_EE_D_ENABLEW = dma_enable | kDmaEnableSuspend;
    *R_EE_D1_CHCR = 0;
    *R_EE_D2_CHCR = 0;
    *R_EE_D_ENABLEW = dma_enable;

    // VIF1 first, so it starts no further microprogram or DIRECT transfer.
    *R_EE_VIF1_FBRST = kVif1FbrstReset;

    // VU1, or a running program would XGKICK again (and one stalled in an XGKICK resume with half
    // a packet). Its reset is in VU0's control register 28, which needs COP2: without it this
    // would fault and turn the report into an exception report. Read-modify-write, as libgs does.
    u32 cop0_status = 0;
    asm volatile("mfc0 %0, $12" : "=r"(cop0_status));
    if ((cop0_status & kCop0StatusCu2) != 0)
    {
        u32 vu_fbrst = 0;
        asm volatile("cfc2 %0, $28" : "=r"(vu_fbrst));
        vu_fbrst |= kVuFbrstResetVu1;
        asm volatile("ctc2 %0, $28 \n\t"
                     "sync.p       \n\t"
                     :
                     : "r"(vu_fbrst)
                     : "memory");
    }

    // The GIF last: it drops the open path and anything queued.
    *R_EE_GIF_CTRL = kGifCtrlReset;
}

// Resets channel 2 and the global DMAC registers, so the GIF can be driven by hand whatever state
// the renderer left the DMAC in. Modelled on Sony's DMAC init, hence the parts that look redundant.
void reset_dma()
{
    *reinterpret_cast<volatile u32*>(kD2SadrAddress) = 0;

    // The SDK routine this follows clears channel 3's CHCR here and never D2_CHCR, which current
    // ps2sdk reads as a typo. Kept: reset_graphics_paths stopped channel 2 already.
    *R_EE_D3_CHCR = 0;

    *R_EE_D2_TADR = 0;
    *R_EE_D2_MADR = 0;
    *R_EE_D2_ASR1 = 0;
    *R_EE_D2_ASR0 = 0;

    // A 1 clears a D_STAT status bit but toggles a mask bit (16-31): both writes stay in the low
    // half, so the masks, and the SIF channels, come out as they were.
    *R_EE_D_STAT = kDmaStatNonSifBits;
    *R_EE_D_STAT &= kDmaStatNonSifBits;

    *R_EE_D_CTRL = 0;
    *R_EE_D_PCR = 0;
    *R_EE_D_SQWC = 0;
    *R_EE_D_RBOR = 0;
    *R_EE_D_RBSR = 0;

    *R_EE_D_CTRL |= kDmaCtrlEnable;
}

// A normal-mode transfer into the GIF: 16-byte aligned data, a qword count. Returns once started.
void send_to_gif(const void* data, u32 qword_count)
{
    *R_EE_D2_QWC = qword_count;
    *R_EE_D2_MADR = reinterpret_cast<u32>(data);
    *R_EE_D2_CHCR = kDmaChcrStart | kDmaChcrDirFromMemory;
}

void wait_gif()
{
    // Busy: this runs on crash paths and final messages only.
    while ((*R_EE_D2_CHCR & kDmaChcrStart) != 0)
    {
    }
}

bool console_is_pal()
{
    char rom_name[16] = {};
    GetRomName(rom_name);
    return rom_name[4] == 'E';
}

u32 to_gs_color(Color color)
{
    return static_cast<u32>(color.r) | (static_cast<u32>(color.g) << 8) | (static_cast<u32>(color.b) << 16) |
           (static_cast<u32>(kColorAlphaOpaque) << 24);
}

void draw_glyph(u32 column, u32 row, u32 color, char ch)
{
    if (column >= kColumns || row >= kRows)
    {
        return;
    }

    // The GIF reads both straight from RAM: every store goes through the uncached segment.
    auto* const packet = static_cast<GlyphPacket*>(UNCACHED_SEG(&s_glyph_packet));
    auto* const pixels = static_cast<u32*>(UNCACHED_SEG(s_glyph_pixels));

    // A two-pixel margin at the sides and between characters.
    const u32 x = column * kCellSize + 2;
    const u32 y = row * kCellSize + 2;
    packet->trxpos.data = GS_SET_TRXPOS(0, 0, x, y, 0);

    // The transfer setup goes out while the glyph expands.
    send_to_gif(&s_glyph_packet, kGlyphPacketQwords);

    // Unset bits take the background, so the blit also erases whatever the cell held.
    const u32 code = static_cast<u8>(ch);
    const u32 glyph = code >= detail::kFontFirstGlyph && code < detail::kFontFirstGlyph + detail::kFontGlyphCount
                          ? code - detail::kFontFirstGlyph
                          : static_cast<u32>('?') - detail::kFontFirstGlyph;
    const u8* const rows = detail::kFont8x8[glyph];

    for (u32 py = 0; py < kGlyphSize; ++py)
    {
        for (u32 px = 0; px < kGlyphSize; ++px)
        {
            const bool lit = (rows[py] & (0x80u >> px)) != 0;
            pixels[py * kGlyphSize + px] = lit ? color : s_background;
        }
    }

    wait_gif();
    send_to_gif(s_glyph_pixels, kGlyphPixelQwords);
    wait_gif();
}

// The cursor to the start of the next line, which is cleared.
void next_line()
{
    s_column = 0;
    ++s_row;
    if (s_row == kRows)
    {
        s_row = 0;
    }

    clear_line(s_row);
}

} // namespace

EMBER_COLD_FN void begin()
{
    reset_graphics_paths();
    reset_dma();

    // Interlaced, in SetGsCrt's FRAME mode, which set_video_mode turns to FIELD.
    const StandardDisplay& display = console_is_pal() ? kPalDisplay : kNtscDisplay;
    reset_gs(1, display.crt_mode, 1);
    set_video_mode(display);

    wait_gif();
    send_to_gif(&s_setup_packet, kSetupPacketQwords);
    wait_gif();

    s_begun = true;
    s_column = 0;
    s_row = 0;
}

EMBER_COLD_FN void print(const char* fmt, ...)
{
    if (!s_begun)
    {
        begin();
    }

    va_list args;
    va_start(args, fmt);
    const int written = std::vsnprintf(s_text, sizeof(s_text), fmt, args);
    va_end(args);

    if (written <= 0)
    {
        return;
    }

    // vsnprintf returns the untruncated length.
    const usize length =
        static_cast<usize>(written) < sizeof(s_text) ? static_cast<usize>(written) : sizeof(s_text) - 1;

    for (usize i = 0; i < length; ++i)
    {
        const char c = s_text[i];
        if (c == '\n')
        {
            next_line();
        }
        else if (c == '\t')
        {
            do
            {
                draw_glyph(s_column, s_row, s_text_color, ' ');
                ++s_column;
            } while (s_column < kColumns && s_column % 4 != 0);
        }
        else
        {
            // Wrap lazily, so a full line followed by '\n' leaves no blank row.
            if (s_column >= kColumns)
            {
                next_line();
            }

            draw_glyph(s_column, s_row, s_text_color, c);
            ++s_column;
        }
    }
}

void set_colors(Color text, Color background)
{
    s_text_color = to_gs_color(text);
    s_background = to_gs_color(background);
}

void set_cursor(u32 column, u32 row)
{
    s_column = column < kColumns ? column : kColumns - 1;
    s_row = row < kRows ? row : kRows - 1;
}

EMBER_COLD_FN void clear()
{
    for (u32 row = 0; row < kRows; ++row)
    {
        clear_line(row);
    }

    s_column = 0;
    s_row = 0;
}

EMBER_COLD_FN void clear_line(u32 row)
{
    if (!s_begun)
    {
        begin();
    }

    for (u32 column = 0; column < kColumns; ++column)
    {
        draw_glyph(column, row, s_background, ' ');
    }
}

} // namespace ember::debug::screen

#endif // EMBER_ENABLE_DEBUG_SCREEN
