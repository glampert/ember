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
//     No display list or VU code, only gfx's encoders: what a crash screen needs once the renderer
//     has failed. The renderer must not present afterwards.
//   - A fatal error can land while the renderer's chain is in flight, or because it wedged (a VU1
//     program that never ends, a GIF packet that never reaches EOP); the GIF then never grants
//     PATH3 and the first wait spins on a blank screen. So begin() resets every path into the GS
//     first (gfx::reset_paths, in libgs's GsResetPath order; ps2-platform.md, fatal paths). Only a
//     console shows it.
//   - Transfers are not clipped by the scissor and wrap in VRAM past the buffer's width, so the
//     character grid is checked before every glyph (gs-renderer.md).
// ================================================================================================

#include "ember/engine/debug/screen.hpp"

#include "ember/engine/ps2/debug/font.hpp"
#include "ember/engine/ps2/gfx/gs/gif.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"
#include "ember/engine/ps2/gfx/reset.hpp"

#include <ee_regs.h>   // R_EE_*: the GS privileged and DMAC registers
#include <kernel.h>    // SetGsCrt, GsPutIMR, UNCACHED_SEG
#include <rom0_info.h> // GetRomName

#include <cstdarg>
#include <cstdio>

#if EMBER_ENABLE_DEBUG_SCREEN

namespace ember::debug::screen
{
namespace
{

namespace gs = gfx::gs;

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

using gs::to_fixed_12_4;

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

static_assert(gs::display(636, 50, 4, 2, 2560, 448) == 0x001BF9FF0983227Cull,
              "gs::display must pack the SDK debug screen's value");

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
    gs::ad_tag(kSetupRegCount, /* eop = */ true).lo,
    gs::ad_tag(kSetupRegCount, /* eop = */ true).hi,
    {
        // Our 32-bit buffer at the very start of VRAM, no write mask.
        { gs::frame(kFrameBufferBasePage, kFrameBufferWidthIn64s, gs::Psm::Ct32, 0), static_cast<u64>(gs::Reg::Frame) },
        { gs::zbuf(kZBufferBasePage, gs::Psm::Z32, /* mask = */ false), static_cast<u64>(gs::Reg::Zbuf) },

        // The window inside the drawing space, everything clipped to it.
        { gs::xyoffset(to_fixed_12_4(kDrawOriginX), to_fixed_12_4(kDrawOriginY)), static_cast<u64>(gs::Reg::XyOffset) },
        { gs::scissor(0, kFrameBufferWidth - 1, 0, kFrameBufferHeight - 1), static_cast<u64>(gs::Reg::Scissor) },

        { gs::prmodecont(true), static_cast<u64>(gs::Reg::PrModeCont) }, // primitive state from PRIM, not PRMODE
        { gs::colclamp(true), static_cast<u64>(gs::Reg::ColClamp) },     // clamp, don't wrap
        { gs::dthe(false), static_cast<u64>(gs::Reg::Dthe) },            // no dithering

        // ZTE must stay 1 (the GS cannot turn depth testing off), so the method is what changes:
        // GREATER at rest, ALWAYS for the clearing sprite over a never-cleared depth buffer.
        { gs::test({ .depth = gs::ZTest::Greater }), static_cast<u64>(gs::Reg::Test) },
        { gs::test({ .depth = gs::ZTest::Always }), static_cast<u64>(gs::Reg::Test) },

        // One opaque black sprite over the whole buffer, its corners biased by the origin.
        { gs::prim({ .type = gs::PrimType::Sprite }), static_cast<u64>(gs::Reg::Prim) },
        { gs::rgbaq(0, 0, 0, 0), static_cast<u64>(gs::Reg::Rgbaq) },
        { gs::xyz(to_fixed_12_4(kDrawOriginX), to_fixed_12_4(kDrawOriginY), 0), static_cast<u64>(gs::Reg::Xyz2) },
        { gs::xyz(to_fixed_12_4(kDrawOriginX + kFrameBufferWidth), to_fixed_12_4(kDrawOriginY + kFrameBufferHeight), 0),
          static_cast<u64>(gs::Reg::Xyz2) },

        // The depth test as it was before the clear.
        { gs::test({ .depth = gs::ZTest::Greater }), static_cast<u64>(gs::Reg::Test) },
    }
};

// Patched in place, through the uncached segment, for every glyph.
// BITBLTBUF's destination is in blocks: 32 a page.
alignas(16) static GlyphPacket s_glyph_packet = {
    gs::ad_tag(kGlyphRegCount, /* eop = */ false).lo,
    gs::ad_tag(kGlyphRegCount, /* eop = */ false).hi,
    { gs::bitbltbuf(0, 0, gs::Psm::Ct32, kFrameBufferBasePage* gs::kBlocksPerPage, kFrameBufferWidthIn64s,
                    gs::Psm::Ct32),
      static_cast<u64>(gs::Reg::BitBltBuf) },
    { gs::trxpos(0, 0, 0, 0), static_cast<u64>(gs::Reg::TrxPos) },
    { gs::trxreg(kGlyphSize, kGlyphSize), static_cast<u64>(gs::Reg::TrxReg) },
    { gs::trxdir(gs::TransferDir::HostToLocal), static_cast<u64>(gs::Reg::TrxDir) },
    // EOP ends PATH3's packet with each glyph: an open packet keeps the GIF on PATH3 (GIF_STAT
    // APATH 3), which a renderer starting afterwards would find before it resets the GIF.
    gs::image_tag(kGlyphPixelQwords, /* eop = */ true).lo,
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

// Soft-resets the GS and programs the CRT controller.
void reset_gs(s16 interlace, s16 video_mode, s16 field_mode)
{
    *R_EE_GS_CSR = gs::kCsrReset;
    GsPutIMR(gs::kImrAllMasked | 0x8000u); // every GS interrupt masked: this polls
    SetGsCrt(interlace, video_mode, field_mode);
}

// Read circuit 2 shows our buffer over the visible raster, at the standard's picture origin.
void set_video_mode(const StandardDisplay& display)
{
    // EN2 only; the output alpha from ALP (0xFF), not the buffer.
    *R_EE_GS_PMODE =
        gs::pmode(false, true, gs::MergeAlpha::Constant, gs::OutputAlpha::Circuit2, gs::BlendTarget::Circuit2, 0xFF);

    // INT 1, FFMD 0 (FIELD: each field reads every other line), over SetGsCrt's FRAME.
    *R_EE_GS_SMODE2 = gs::smode2(true, false);

    // FBP 0, FBW 10 (640), PSMCT32.
    *R_EE_GS_DISPFB2 = gs::dispfb(kFrameBufferBasePage, kFrameBufferWidthIn64s, gs::Psm::Ct32, 0, 0);

    // MAGH 4x and MAGV 2x stretch 640 x 224 over DW 2560 and DH 448: all of NTSC's lines, PAL's
    // top 448 of 512.
    *R_EE_GS_DISPLAY2 = gs::display(display.display_x, display.display_y, 4, 2, 2560, 448);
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
    packet->trxpos.data = gs::trxpos(0, 0, x, y);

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
    gfx::reset_paths();
    gfx::reset_gif_channel();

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
