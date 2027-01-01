// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: display_mode_tests.cpp
// Brief: Display modes and VRAM layouts (engine/ps2/gfx/gs/display_mode.hpp) on both platforms:
//        rendering.md §1.6's page counts, the format pairs the GS rejects, page-row padding and
//        the display registers each mode computes.
// ================================================================================================

#include "ember/engine/ps2/gfx/gs/display_mode.hpp"
#include "ember/engine/test/test.hpp"

#include <string_view>

using namespace ember;
using namespace ember::gfx;

namespace
{

gs::DisplayMode mode(gs::Standard standard, gs::FrameFormat format, gs::DepthFormat depth = gs::DepthFormat::Depth16,
                     gs::Interlace interlace = gs::Interlace::Field, gs::Output output = gs::Output::Interlaced)
{
    gs::DisplayMode m;
    m.standard = standard;
    m.frame_format = format;
    m.depth_format = depth;
    m.interlace = interlace;
    m.output = output;
    return m;
}

} // namespace

EMBER_TEST(DisplayMode, LayoutTable)
{
    using F = gs::FrameFormat;
    using S = gs::Standard;

    // rendering.md §1.6: NTSC 640x448.
    EMBER_CHECK_EQ(gs::plan_layout(mode(S::Ntsc, F::Color32)).fixed_pages, 350u);
    EMBER_CHECK_EQ(gs::plan_layout(mode(S::Ntsc, F::Color32Display16)).fixed_pages, 280u);
    EMBER_CHECK_EQ(gs::plan_layout(mode(S::Ntsc, F::Color16)).fixed_pages, 210u);

    // PAL 640x512.
    EMBER_CHECK_EQ(gs::plan_layout(mode(S::Pal, F::Color32)).fixed_pages, 400u);
    EMBER_CHECK_EQ(gs::plan_layout(mode(S::Pal, F::Color16)).fixed_pages, 240u);

    // 480p 640x480: CT16 pads 480 lines to 512 (7.5 page rows would spill into the next buffer).
    const gs::VramLayout progressive = gs::plan_layout(
        mode(S::Ntsc, F::Color16, gs::DepthFormat::Depth16, gs::Interlace::Frame, gs::Output::Progressive480));
    EMBER_CHECK_EQ(progressive.fixed_pages, 240u);
    EMBER_CHECK_EQ(progressive.height, 480u);
    EMBER_CHECK_EQ(progressive.draw_page[1], 80u);

    // PSMZ32 doubles depth: 140 pages instead of 70.
    const gs::VramLayout deep = gs::plan_layout(mode(S::Ntsc, F::Color32, gs::DepthFormat::Depth32));
    EMBER_CHECK_EQ(deep.fixed_pages, 420u);
    EMBER_CHECK(deep.depth == gs::Psm::Z32);
    EMBER_CHECK_EQ(deep.texture_begin_block, 420u * 32u);
    EMBER_CHECK_EQ(deep.texture_end_block, 16384u);
}

EMBER_TEST(DisplayMode, LayoutPlacement)
{
    // 32/32: two CT32 buffers of 140 pages, then Z16S.
    const gs::VramLayout full = gs::plan_layout(mode(gs::Standard::Ntsc, gs::FrameFormat::Color32));
    EMBER_CHECK(full.draw_page[0] == 0 && full.draw_page[1] == 140 && full.depth_page == 280);
    EMBER_CHECK(full.draw == gs::Psm::Ct32 && full.display == gs::Psm::Ct32 && full.depth == gs::Psm::Z16S);
    EMBER_CHECK(!full.split_display);

    // 32/16: one draw buffer for both contexts, the CT16S display buffer after it.
    const gs::VramLayout split = gs::plan_layout(mode(gs::Standard::Ntsc, gs::FrameFormat::Color32Display16));
    EMBER_CHECK(split.draw_page[0] == 0 && split.draw_page[1] == 0);
    EMBER_CHECK(split.display_page == 140 && split.depth_page == 210);
    EMBER_CHECK(split.display == gs::Psm::Ct16S && split.split_display);

    // FRAME mode halves the buffer: 224 CT32 lines are 7 page rows, 224 CT16 lines pad to 256.
    const gs::VramLayout half = gs::plan_layout(
        mode(gs::Standard::Ntsc, gs::FrameFormat::Color16, gs::DepthFormat::Depth16, gs::Interlace::Frame));
    EMBER_CHECK_EQ(half.height, 224u);
    EMBER_CHECK_EQ(half.draw_page[1], 40u);
    EMBER_CHECK_EQ(gs::buffer_pages(gs::Psm::Ct32, 640, 224), 70u);

    EMBER_CHECK_EQ(gs::page_height(gs::Psm::Ct16S), 64u);
    EMBER_CHECK_EQ(gs::page_height(gs::Psm::Z32), 32u);
}

EMBER_TEST(DisplayMode, RejectsInvalidPairs)
{
    EMBER_CHECK(gs::validate(mode(gs::Standard::Ntsc, gs::FrameFormat::Color16, gs::DepthFormat::Depth32)) != nullptr);
    EMBER_CHECK(gs::validate(mode(gs::Standard::Pal, gs::FrameFormat::Color16, gs::DepthFormat::Depth16,
                                  gs::Interlace::Field, gs::Output::Progressive480)) != nullptr);
    EMBER_CHECK(gs::validate(mode(gs::Standard::Pal, gs::FrameFormat::Color32Display16, gs::DepthFormat::Depth32)) ==
                nullptr);

    // Depth pairs with colour by group.
    EMBER_CHECK(gs::depth_psm(gs::FrameFormat::Color16, gs::DepthFormat::Depth16) == gs::Psm::Z16);
    EMBER_CHECK(gs::depth_psm(gs::FrameFormat::Color32, gs::DepthFormat::Depth16) == gs::Psm::Z16S);
    EMBER_CHECK(gs::depth_psm(gs::FrameFormat::Color32Display16, gs::DepthFormat::Depth32) == gs::Psm::Z32);
}

EMBER_TEST(DisplayMode, Heights)
{
    EMBER_CHECK_EQ(gs::buffer_height(mode(gs::Standard::Ntsc, gs::FrameFormat::Color32)), 448u);
    EMBER_CHECK_EQ(gs::buffer_height(mode(gs::Standard::Pal, gs::FrameFormat::Color32)), 512u);
    EMBER_CHECK_EQ(gs::buffer_height(mode(gs::Standard::Pal, gs::FrameFormat::Color32, gs::DepthFormat::Depth16,
                                          gs::Interlace::Frame)),
                   256u);
    EMBER_CHECK_EQ(gs::buffer_height(mode(gs::Standard::Pal, gs::FrameFormat::Color32, gs::DepthFormat::Depth16,
                                          gs::Interlace::Frame, gs::Output::Progressive480)),
                   480u);
}

EMBER_TEST(DisplayMode, InterlacedRegisters)
{
    // NTSC FIELD: libgraph's origin 652/26, doubled less one line; 4 clocks a pixel; the flicker
    // filter's second circuit a line shorter and a line down.
    const gs::DisplayMode ntsc = mode(gs::Standard::Ntsc, gs::FrameFormat::Color32);
    const gs::DisplayTiming timing = gs::display_timing(ntsc);
    EMBER_CHECK(timing.filter);
    EMBER_CHECK_EQ(timing.display1, gs::display(652, 50, 4, 1, 2560, 448));
    EMBER_CHECK_EQ(timing.display2, gs::display(652, 50, 4, 1, 2560, 447));
    EMBER_CHECK_EQ(timing.pmode, u64{ 0x7027 });

    const gs::DisplayBuffers buffers = gs::display_buffers(ntsc, 140, gs::Psm::Ct32);
    EMBER_CHECK_EQ(buffers.dispfb1, gs::dispfb(140, 10, gs::Psm::Ct32, 0, 0));
    EMBER_CHECK_EQ(buffers.dispfb2, gs::dispfb(140, 10, gs::Psm::Ct32, 0, 1));

    const gs::CrtMode crt = gs::crt_mode(ntsc);
    EMBER_CHECK(crt.interlaced == 1 && crt.mode == 2 && crt.frame_mode == 0);

    // PAL FRAME: 680/37 undoubled, 256 lines a field, no filter: both circuits at row 0.
    const gs::DisplayMode pal_frame =
        mode(gs::Standard::Pal, gs::FrameFormat::Color16, gs::DepthFormat::Depth16, gs::Interlace::Frame);
    const gs::DisplayTiming frame_timing = gs::display_timing(pal_frame);
    EMBER_CHECK(!frame_timing.filter);
    EMBER_CHECK_EQ(frame_timing.display1, gs::display(680, 37, 4, 1, 2560, 256));
    EMBER_CHECK_EQ(frame_timing.display2, frame_timing.display1);
    EMBER_CHECK_EQ(frame_timing.pmode, u64{ 0x8046 });
    EMBER_CHECK_EQ(gs::display_buffers(pal_frame, 0, gs::Psm::Ct16).dispfb2, gs::dispfb(0, 10, gs::Psm::Ct16, 0, 0));

    const gs::CrtMode pal_crt = gs::crt_mode(pal_frame);
    EMBER_CHECK(pal_crt.interlaced == 1 && pal_crt.mode == 3 && pal_crt.frame_mode == 1);

    // PAL FIELD's origin: (37 - 1) * 2.
    const gs::DisplayTiming pal_field = gs::display_timing(mode(gs::Standard::Pal, gs::FrameFormat::Color32));
    EMBER_CHECK_EQ(pal_field.display1, gs::display(680, 72, 4, 1, 2560, 512));
}

EMBER_TEST(DisplayMode, ProgressiveRegisters)
{
    // 480p: 640 pixels at 2 clocks are 1280 of the line's 1440, centred (+80) on gsKit's 232/35,
    // plus the board's offsets; MAGH register 1, never interlaced's 3 (gs-renderer.md).
    const gs::DisplayMode progressive = mode(gs::Standard::Ntsc, gs::FrameFormat::Color16, gs::DepthFormat::Depth16,
                                             gs::Interlace::Frame, gs::Output::Progressive480);
    const gs::DisplayTiming timing = gs::display_timing(progressive);
    EMBER_CHECK(!timing.filter);
    EMBER_CHECK_EQ(timing.display1, gs::display(312, 35, 2, 1, 1280, 480));
    EMBER_CHECK_EQ((timing.display1 >> 23) & 0xFu, u64{ 1 });
    EMBER_CHECK_EQ(gs::display_timing(progressive, 4, -2).display2, gs::display(316, 33, 2, 1, 1280, 480));

    const gs::CrtMode crt = gs::crt_mode(progressive);
    EMBER_CHECK(crt.interlaced == 0 && crt.mode == 0x50 && crt.frame_mode == 1);
}

namespace
{

gs::DisplayMode hd(gs::Output output)
{
    return mode(gs::Standard::Ntsc, gs::FrameFormat::Color16, gs::DepthFormat::None, gs::Interlace::Frame, output);
}

} // namespace

EMBER_TEST(DisplayMode, HdLayouts)
{
    // 720p: two 1280x720 PSMCT16 buffers, 20 pages across and 12 page rows (720 lines pad to 768),
    // 240 pages each; no depth. 32 pages of 512 left.
    const gs::VramLayout p720 = gs::plan_layout(hd(gs::Output::Progressive720));
    EMBER_CHECK(p720.width == 1280 && p720.height == 720);
    EMBER_CHECK(p720.draw_page[0] == 0 && p720.draw_page[1] == 240);
    EMBER_CHECK_EQ(p720.fixed_pages, 480u);
    EMBER_CHECK(!p720.has_depth);
    EMBER_CHECK(p720.draw == gs::Psm::Ct16 && p720.display == gs::Psm::Ct16);
    EMBER_CHECK_EQ(p720.texture_begin_block, 480u * 32u);

    // 1080i: two 1920x512 FRAME-mode fields, 30 pages across and exactly 8 page rows.
    const gs::VramLayout i1080 = gs::plan_layout(hd(gs::Output::Interlaced1080));
    EMBER_CHECK(i1080.width == 1920 && i1080.height == 512);
    EMBER_CHECK(i1080.draw_page[0] == 0 && i1080.draw_page[1] == 240);
    EMBER_CHECK_EQ(i1080.fixed_pages, 480u);
    EMBER_CHECK_EQ(gs::visible_lines(hd(gs::Output::Interlaced1080)), 1024u);
    EMBER_CHECK_EQ(gs::display_width(hd(gs::Output::Interlaced1080)), 1920u);

    // Without depth an SD mode keeps only its colour buffers: 16/16 NTSC is 140 pages, 32/32 280.
    EMBER_CHECK_EQ(
        gs::plan_layout(mode(gs::Standard::Ntsc, gs::FrameFormat::Color16, gs::DepthFormat::None)).fixed_pages, 140u);
    EMBER_CHECK_EQ(
        gs::plan_layout(mode(gs::Standard::Ntsc, gs::FrameFormat::Color32, gs::DepthFormat::None)).fixed_pages, 280u);
    EMBER_CHECK_EQ(gs::display_width(mode(gs::Standard::Pal, gs::FrameFormat::Color32)), 640u);
}

EMBER_TEST(DisplayMode, HdRejectsWhatDoesNotFit)
{
    using O = gs::Output;
    for (const O output : { O::Progressive720, O::Interlaced1080 })
    {
        EMBER_CHECK(gs::validate(hd(output)) == nullptr);

        gs::DisplayMode deep = hd(output);
        deep.depth_format = gs::DepthFormat::Depth16;
        EMBER_CHECK(gs::validate(deep) != nullptr);

        gs::DisplayMode wide = hd(output);
        wide.frame_format = gs::FrameFormat::Color32;
        EMBER_CHECK(gs::validate(wide) != nullptr);

        gs::DisplayMode field = hd(output);
        field.interlace = gs::Interlace::Field;
        EMBER_CHECK(gs::validate(field) != nullptr);
    }
    EMBER_CHECK(std::string_view{ gs::validate(
                                      []
                                      {
                                          gs::DisplayMode m = hd(gs::Output::Progressive720);
                                          m.depth_format = gs::DepthFormat::Depth16;
                                          return m;
                                      }()) }
                    .find("480 of VRAM's 512 pages") != std::string_view::npos);
}

EMBER_TEST(DisplayMode, HdRegisters)
{
    // 720p: gsKit's 306/24 over 1280 clocks and 720 lines; the buffer fills it at 1 clock a pixel,
    // so nothing to centre. Only circuit 2 shows it, without the filter.
    const gs::DisplayMode p720 = hd(gs::Output::Progressive720);
    const gs::DisplayTiming timing = gs::display_timing(p720);
    EMBER_CHECK(!timing.filter && !timing.set_smode2);
    EMBER_CHECK_EQ(timing.display1, gs::display(306, 24, 1, 1, 1280, 720));
    EMBER_CHECK_EQ(timing.display2, timing.display1);
    EMBER_CHECK_EQ(timing.pmode, u64{ 0x8046 });
    EMBER_CHECK_EQ(gs::display_timing(p720, 4, -2).display1, gs::display(310, 22, 1, 1, 1280, 720));
    const gs::CrtMode crt720 = gs::crt_mode(p720);
    EMBER_CHECK(crt720.interlaced == 0 && crt720.mode == 0x52 && crt720.frame_mode == 1);
    EMBER_CHECK_EQ(gs::display_buffers(p720, 240, gs::Psm::Ct16).dispfb1, gs::dispfb(240, 20, gs::Psm::Ct16, 0, 0));

    // 1080i: gsKit's 236/38 over 1920 clocks and 1080 lines; 512 rows at 2 lines each are 1024,
    // centred 28 lines down (66, even), and a FRAME-mode field sees MAGV one less: register 0.
    // SMODE2 is written after SetGsCrt as interlaced FRAME mode.
    const gs::DisplayMode i1080 = hd(gs::Output::Interlaced1080);
    const gs::DisplayTiming field = gs::display_timing(i1080);
    EMBER_CHECK_EQ(field.display1, gs::display(236, 66, 1, 1, 1920, 1024));
    EMBER_CHECK_EQ((field.display1 >> 27) & 0x3u, u64{ 0 });
    EMBER_CHECK(field.set_smode2);
    EMBER_CHECK_EQ(field.smode2, gs::smode2(true, true));
    EMBER_CHECK_EQ(field.smode2, u64{ 3 });
    // The board's offsets keep the start even: 38 + 28 + 1 is 67, taken back to 66.
    EMBER_CHECK_EQ(gs::display_timing(i1080, 3, 1).display1, gs::display(239, 66, 1, 1, 1920, 1024));
    const gs::CrtMode crt1080 = gs::crt_mode(i1080);
    EMBER_CHECK(crt1080.interlaced == 1 && crt1080.mode == 0x51 && crt1080.frame_mode == 1);
    EMBER_CHECK_EQ(gs::display_buffers(i1080, 0, gs::Psm::Ct16).dispfb2, gs::dispfb(0, 30, gs::Psm::Ct16, 0, 0));

    EMBER_CHECK(std::string_view{ gs::output_name(p720) } == "720p");
    EMBER_CHECK(std::string_view{ gs::output_name(i1080) } == "1080i");
    EMBER_CHECK(std::string_view{ gs::output_name(mode(gs::Standard::Pal, gs::FrameFormat::Color32)) } == "PAL");
}
