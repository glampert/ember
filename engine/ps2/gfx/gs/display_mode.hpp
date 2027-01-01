// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: display_mode.hpp
// Brief: Display modes, VRAM layouts and the display registers that follow from them
//        (rendering.md §1.1 and §1.6). Pure and host-safe: gs::Device applies what these compute,
//        and the host tests check it against the layout table.
//
// Interlaced modes take libgraph's picture origins (ps2sdk ee/graph/src/graph_mode.c: NTSC 652/26,
// PAL 680/37 over a 2560-clock line) and its flicker filter: both read circuits on one buffer,
// circuit 2 a line down (DISPFB2.DBY 1, DISPLAY2 one line shorter) and circuit 1 merged over it at
// a constant alpha of 0x70. 480p takes gsKit's origin (232/35 over 1440 clocks, 480 lines), the
// magnification that fits a 640-pixel buffer (2 clocks a pixel), centred, plus the board's own
// offsets from the BIOS. 720p and 1080i (D-72) take gsKit's origins, set on a console for its
// hi-res modes (720p 306/24 over 1280 clocks and 720 lines, 1080i 236/38 over 1920 and 1080), and
// the same fit: two PSMCT16 buffers without depth, 1280x720 and 1920x512 (1080i in FRAME mode,
// each field the whole buffer: 1024 of its 1080 lines). Ported from quake2-ps2's video_mode.cpp
// (DtvDisplay, its experimental_hi-res branch for 720p and 1080i) and doom3-bfg-ps2's gs.cpp
// (LayOutBuffers, PaddedRows); docs/reuse.md.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"
#include "ember/engine/types.hpp"

namespace ember::gfx::gs
{

enum class Standard : u8
{
    Auto, // the console's own, from its ROM (resolved by Device::init)
    Ntsc,
    Pal,
};

enum class Output : u8
{
    Interlaced,     // the standard's 480i/576i
    Progressive480, // 480p, 59.94 Hz, whatever the standard
    Progressive720, // 720p, 59.94 Hz: 1280x720, two PSMCT16 buffers, no depth (D-72)
    Interlaced1080, // 1080i, 59.94 fields: 1920x512 FRAME-mode fields, no depth (D-72)
};

// SMODE2.FFMD for interlaced output: FIELD reads every other line of a full-height buffer (with
// the flicker filter); FRAME reads every line of a half-height buffer on both fields.
enum class Interlace : u8
{
    Field,
    Frame,
};

enum class FrameFormat : u8
{
    Color16,          // 16/16: two PSMCT16 buffers + PSMZ16
    Color32Display16, // 32/16: one PSMCT32 draw buffer, copied at present into one PSMCT16S
    Color32,          // 32/32: two PSMCT32 buffers
};

enum class DepthFormat : u8
{
    Depth16, // PSMZ16 with 16-bit colour, PSMZ16S with 32-bit colour
    Depth32, // PSMZ32, 32-bit colour only
    None,    // no depth buffer: draws paint in the order they come (TEST ALWAYS, ZBUF masked)
};

struct DisplayMode
{
    Output output = Output::Interlaced;
    Standard standard = Standard::Auto;
    Interlace interlace = Interlace::Field;
    FrameFormat frame_format = FrameFormat::Color32;
    DepthFormat depth_format = DepthFormat::Depth16;
};

constexpr bool operator==(const DisplayMode& a, const DisplayMode& b)
{
    return a.output == b.output && a.standard == b.standard && a.interlace == b.interlace &&
           a.frame_format == b.frame_format && a.depth_format == b.depth_format;
}

// The HD outputs: too large for depth or 32-bit colour next to two buffers.
constexpr bool is_hd(const DisplayMode& mode)
{
    return mode.output == Output::Progressive720 || mode.output == Output::Interlaced1080;
}

// The digital outputs: progressive, or 1080i's interlaced FRAME mode, without the flicker filter.
constexpr bool is_digital(const DisplayMode& mode)
{
    return mode.output != Output::Interlaced;
}

// The standard-definition width: 640 pixels.
constexpr u32 kSdWidth = 640;

// The buffers' width: 640, 1280 at 720p, 1920 at 1080i.
constexpr u32 display_width(const DisplayMode& mode)
{
    return mode.output == Output::Progressive720 ? 1280u : mode.output == Output::Interlaced1080 ? 1920u : kSdWidth;
}

// The lines the picture shows: NTSC 448, PAL 512, 480p 480, 720p 720, 1080i 1024 (two fields of
// 512 lines).
constexpr u32 visible_lines(const DisplayMode& mode)
{
    EMBER_ASSERT(mode.standard != Standard::Auto);
    if (mode.output == Output::Progressive480)
    {
        return 480;
    }
    if (mode.output == Output::Progressive720)
    {
        return 720;
    }
    if (mode.output == Output::Interlaced1080)
    {
        return 1024;
    }
    return mode.standard == Standard::Pal ? 512u : 448u;
}

// The lines the frame buffer holds: half the picture in interlaced FRAME mode (1080i's fields).
constexpr u32 buffer_height(const DisplayMode& mode)
{
    const u32 lines = visible_lines(mode);
    const bool interlaced_frame = (mode.output == Output::Interlaced && mode.interlace == Interlace::Frame) ||
                                  mode.output == Output::Interlaced1080;
    return interlaced_frame ? lines / 2 : lines;
}

constexpr Psm draw_psm(FrameFormat format)
{
    return format == FrameFormat::Color16 ? Psm::Ct16 : Psm::Ct32;
}

// What the read circuits show: the 32/16 copy's PSMCT16S, else the draw format.
constexpr Psm display_psm(FrameFormat format)
{
    return format == FrameFormat::Color32Display16 ? Psm::Ct16S : draw_psm(format);
}

// The depth buffer's format; without one, the format a masked ZBUF names (of the colour's group).
constexpr Psm depth_psm(FrameFormat format, DepthFormat depth)
{
    if (depth == DepthFormat::Depth32)
    {
        return Psm::Z32;
    }
    return format == FrameFormat::Color16 ? Psm::Z16 : Psm::Z16S;
}

constexpr bool is_16_bit(Psm psm)
{
    return psm == Psm::Ct16 || psm == Psm::Ct16S || psm == Psm::Z16 || psm == Psm::Z16S;
}

// A page is 64 x 32 pixels in the 32-bit formats and 64 x 64 in the 16-bit ones. Buffers are
// sized in whole page rows (gs-renderer.md: 480 lines of PSMCT16 take 512), never w*h*bpp/8192.
constexpr u32 page_height(Psm psm)
{
    return is_16_bit(psm) ? 64u : 32u;
}

constexpr u32 buffer_pages(Psm psm, u32 width, u32 height)
{
    const u32 rows = (height + page_height(psm) - 1) / page_height(psm);
    return ((width + 63) / 64) * rows;
}

// Where everything sits, page-aligned from VRAM address 0: the colour buffers, the 32/16 display
// buffer, the depth buffer, then the textures' blocks to the end of VRAM.
struct VramLayout
{
    u32 draw_page[2] = {}; // the two draw buffers (the same one in 32/16)
    u32 display_page = 0;  // 32/16: the PSMCT16S buffer the copy writes; else unused
    u32 depth_page = 0;
    u32 fixed_pages = 0; // everything above: VRAM the textures cannot have
    u32 texture_begin_block = 0;
    u32 texture_end_block = 0;
    Psm draw = Psm::Ct32;
    Psm display = Psm::Ct32;
    Psm depth = Psm::Z16S;
    u32 width = 0;
    u32 height = 0; // the buffers' lines
    bool split_display = false;
    bool has_depth = true; // DepthFormat::None: no depth pages, ZBUF masked
};

constexpr VramLayout layout_for(const DisplayMode& mode)
{
    VramLayout layout;
    layout.width = display_width(mode);
    layout.height = buffer_height(mode);
    layout.draw = draw_psm(mode.frame_format);
    layout.display = display_psm(mode.frame_format);
    layout.depth = depth_psm(mode.frame_format, mode.depth_format);
    layout.split_display = mode.frame_format == FrameFormat::Color32Display16;

    const u32 draw_pages = buffer_pages(layout.draw, layout.width, layout.height);
    u32 page = 0;

    layout.draw_page[0] = page;
    page += draw_pages;

    if (layout.split_display)
    {
        layout.draw_page[1] = layout.draw_page[0];
        layout.display_page = page;
        page += buffer_pages(layout.display, layout.width, layout.height);
    }
    else
    {
        layout.draw_page[1] = page;
        page += draw_pages;
    }

    layout.has_depth = mode.depth_format != DepthFormat::None;
    if (layout.has_depth)
    {
        layout.depth_page = page;
        page += buffer_pages(layout.depth, layout.width, layout.height);
    }

    layout.fixed_pages = page;
    layout.texture_begin_block = page * kBlocksPerPage;
    layout.texture_end_block = kVramBlocks;
    return layout;
}

// Why a mode cannot run, or nullptr. Depth pairs with colour by group (GS manual 2.5.4); the
// buffers must leave VRAM to spare.
constexpr const char* validate(const DisplayMode& mode)
{
    if (mode.frame_format == FrameFormat::Color16 && mode.depth_format == DepthFormat::Depth32)
    {
        return "PSMZ32 cannot pair with PSMCT16 (depth must be of the colour buffer's group)";
    }
    if (mode.output == Output::Progressive480 && mode.interlace != Interlace::Frame)
    {
        return "480p is progressive: it runs in FRAME mode";
    }
    if (is_hd(mode) && mode.interlace != Interlace::Frame)
    {
        return mode.output == Output::Progressive720 ? "720p is progressive: it runs in FRAME mode"
                                                     : "1080i runs in FRAME mode: each field is the whole buffer";
    }
    if (is_hd(mode) && (mode.frame_format != FrameFormat::Color16 || mode.depth_format != DepthFormat::None))
    {
        return mode.output == Output::Progressive720
                   ? "720p: two 1280x720 PSMCT16 buffers are 480 of VRAM's 512 pages, so it runs 16/16 without "
                     "depth"
                   : "1080i: two 1920x512 PSMCT16 fields are 480 of VRAM's 512 pages, so it runs 16/16 without "
                     "depth";
    }
    if (layout_for(mode).fixed_pages >= kVramPages)
    {
        return "the buffers fill VRAM: nothing is left for textures and palettes";
    }
    return nullptr;
}

constexpr VramLayout plan_layout(const DisplayMode& mode)
{
    EMBER_ASSERT(validate(mode) == nullptr);
    return layout_for(mode);
}

// SetGsCrt's arguments: interlaced, the mode code, FFMD.
struct CrtMode
{
    s16 interlaced = 1;
    s16 mode = 2;
    s16 frame_mode = 0;
};

constexpr CrtMode crt_mode(const DisplayMode& mode)
{
    EMBER_ASSERT(mode.standard != Standard::Auto);
    if (mode.output == Output::Progressive480)
    {
        return { 0, 0x50, 1 };
    }
    if (mode.output == Output::Progressive720)
    {
        return { 0, 0x52, 1 };
    }
    if (mode.output == Output::Interlaced1080)
    {
        return { 1, 0x51, 1 };
    }
    return { 1, static_cast<s16>(mode.standard == Standard::Pal ? 3 : 2),
             static_cast<s16>(mode.interlace == Interlace::Frame ? 1 : 0) };
}

constexpr bool has_flicker_filter(const DisplayMode& mode)
{
    return mode.output == Output::Interlaced && mode.interlace == Interlace::Field;
}

// What the display registers hold for a mode. DISPLAY is write-only on the GS: keep this, never read
// it back.
struct DisplayTiming
{
    u64 display1 = 0;
    u64 display2 = 0;
    u64 pmode = 0;
    bool filter = false;
    // 1080i: SMODE2 written after SetGsCrt, which leaves FFMD at FIELD for that mode (gsKit's fix,
    // quake2-ps2's on a console).
    bool set_smode2 = false;
    u64 smode2 = 0;
};

namespace detail
{

// A digital mode's raster: gsKit's origin, the line's video clocks, the frame's raster lines.
struct DigitalRaster
{
    u32 origin_x;
    u32 origin_y;
    u32 line_clocks;
    u32 lines;
    bool interlaced; // 1080i: each FRAME-mode field scans the whole buffer
};

constexpr DigitalRaster digital_raster(Output output)
{
    return output == Output::Progressive720   ? DigitalRaster{ 306, 24, 1280, 720, false }
           : output == Output::Interlaced1080 ? DigitalRaster{ 236, 38, 1920, 1080, true }
                                              : DigitalRaster{ 232, 35, 1440, 480, false };
}

} // namespace detail

// bios_dx/bios_dy: the board's own offsets for 480p (_GetGsDxDyOffset), 0 where the BIOS has none.
constexpr DisplayTiming display_timing(const DisplayMode& mode, s32 bios_dx = 0, s32 bios_dy = 0)
{
    DisplayTiming timing;
    const u32 height = buffer_height(mode);

    if (is_digital(mode))
    {
        // The magnification that fits the buffer (whole clocks a pixel, whole lines a row), the
        // picture centred in what it leaves: 480p's 640 pixels at 2 clocks are 1280 of 1440.
        const detail::DigitalRaster raster = detail::digital_raster(mode.output);
        const u32 width = display_width(mode);
        const u32 mag_h = raster.line_clocks / width; // 480p 2, 720p and 1080i 1
        const u32 mag_v = raster.lines / height;      // 480p and 720p 1, 1080i 2 (1080 over 512)
        const u32 width_clocks = mag_h * width;
        const u32 lines = mag_v * height;
        const u32 dx =
            static_cast<u32>(static_cast<s32>(raster.origin_x + (raster.line_clocks - width_clocks) / 2) + bios_dx);
        u32 dy = static_cast<u32>(static_cast<s32>(raster.origin_y + (raster.lines - lines) / 2) + bios_dy);

        // 1080i: keep the odd/even start where it is, and since a FRAME-mode field scans the whole
        // buffer, the magnification a field sees is one step less (gsKit's MagV--): 512 rows over
        // 1080 lines are MAGV 0.
        u32 field_mag_v = mag_v;
        if (raster.interlaced)
        {
            dy &= ~1u;
            field_mag_v = mag_v - 1;
        }

        // Only read circuit 2 is on, but both hold the same picture.
        timing.display1 = display(dx, dy, mag_h, field_mag_v, width_clocks, lines);
        timing.display2 = timing.display1;
        timing.pmode = pmode(false, true, MergeAlpha::Circuit1, OutputAlpha::Circuit2, BlendTarget::Circuit2, 0x80);
        timing.set_smode2 = mode.output == Output::Interlaced1080;
        timing.smode2 = timing.set_smode2 ? smode2(true, true) : 0;
        return timing;
    }

    const bool pal = mode.standard == Standard::Pal;
    const u32 origin_x = pal ? 680u : 652u;
    const u32 origin_y = pal ? 37u : 26u;
    const u32 field_lines = pal ? 256u : 224u;
    constexpr u32 kLineClocks = 2560;

    // FIELD mode: each field's lines land on alternate raster lines, so the origin doubles, less
    // the first line, and the picture is both fields' lines (graph_set_screen).
    const bool field = mode.interlace == Interlace::Field;
    const u32 dy = field ? (origin_y - 1) * 2 : origin_y;
    const u32 lines = field ? field_lines * 2 : field_lines;

    const u32 mag_h = kLineClocks / kSdWidth; // 4
    const u32 mag_v = lines / height;         // 1
    timing.filter = has_flicker_filter(mode);
    timing.display1 = display(origin_x, dy, mag_h, mag_v, kLineClocks, height);
    timing.display2 = display(origin_x, dy, mag_h, mag_v, kLineClocks, timing.filter ? height - 1 : height);
    timing.pmode = timing.filter
                       ? pmode(true, true, MergeAlpha::Constant, OutputAlpha::Circuit1, BlendTarget::Circuit2, 0x70)
                       : pmode(false, true, MergeAlpha::Circuit1, OutputAlpha::Circuit2, BlendTarget::Circuit2, 0x80);
    return timing;
}

// DISPFB1/2 for a buffer at `page`: with the filter, circuit 2 reads a line down; without it both
// read row 0 (only circuit 2 is on, and a one-line offset would drop the top line).
struct DisplayBuffers
{
    u64 dispfb1 = 0;
    u64 dispfb2 = 0;
};

constexpr DisplayBuffers display_buffers(const DisplayMode& mode, u32 page, Psm psm)
{
    const bool filter = has_flicker_filter(mode);
    const u32 width_64 = display_width(mode) / 64;
    return { dispfb(page, width_64, psm, 0, 0), dispfb(page, width_64, psm, 0, filter ? 1u : 0u) };
}

// What a mode is called in the log: "480p", "720p", "1080i", or the standard's name.
constexpr const char* output_name(const DisplayMode& mode)
{
    switch (mode.output)
    {
    case Output::Progressive480: return "480p";
    case Output::Progressive720: return "720p";
    case Output::Interlaced1080: return "1080i";
    case Output::Interlaced: break;
    }
    return mode.standard == Standard::Pal ? "PAL" : mode.standard == Standard::Ntsc ? "NTSC" : "auto";
}

constexpr const char* standard_name(Standard standard)
{
    return standard == Standard::Pal ? "PAL" : standard == Standard::Ntsc ? "NTSC" : "auto";
}

constexpr const char* frame_format_name(FrameFormat format)
{
    return format == FrameFormat::Color32 ? "32/32" : format == FrameFormat::Color32Display16 ? "32/16" : "16/16";
}

} // namespace ember::gfx::gs
