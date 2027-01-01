// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: display_tests.cpp
// Brief: Display sizes shared by both backends (renderer/display.hpp): the PS2 canvas of every mode,
//        checked against the GS's own line counts, and the --pc-resolution parser.
// ================================================================================================

#include "ember/engine/ps2/gfx/gs/display_mode.hpp"
#include "ember/engine/renderer/display.hpp"
#include "ember/engine/test/test.hpp"

#include <utility>

using namespace ember;

EMBER_TEST(Display, ConsoleCanvasSizes)
{
    renderer::DisplayConfig display;

    display.standard = renderer::VideoStandard::Ntsc;
    EMBER_CHECK_EQ(renderer::console_canvas_size(display).width, 640);
    EMBER_CHECK_EQ(renderer::console_canvas_size(display).height, 448);

    display.standard = renderer::VideoStandard::Auto; // NTSC off the console
    EMBER_CHECK_EQ(renderer::console_canvas_size(display).height, 448);

    display.standard = renderer::VideoStandard::Pal;
    EMBER_CHECK_EQ(renderer::console_canvas_size(display).height, 512);

    display.interlace = renderer::Interlace::Frame; // FRAME keeps display pixels
    EMBER_CHECK_EQ(renderer::console_canvas_size(display).height, 512);

    display.output = renderer::VideoOutput::Progressive480;
    EMBER_CHECK_EQ(renderer::console_canvas_size(display).width, 640);
    EMBER_CHECK_EQ(renderer::console_canvas_size(display).height, 480);
}

// The PC draws what the GS shows, so captures compare pixel for pixel.
EMBER_TEST(Display, ConsoleCanvasMatchesTheGs)
{
    using namespace gfx;

    const renderer::VideoStandard standards[] = { renderer::VideoStandard::Ntsc, renderer::VideoStandard::Pal };
    const renderer::Interlace interlaces[] = { renderer::Interlace::Field, renderer::Interlace::Frame };

    for (const renderer::VideoStandard standard : standards)
    {
        for (const renderer::Interlace interlace : interlaces)
        {
            renderer::DisplayConfig display;
            display.standard = standard;
            display.interlace = interlace;

            gs::DisplayMode mode;
            mode.standard = standard == renderer::VideoStandard::Pal ? gs::Standard::Pal : gs::Standard::Ntsc;
            mode.interlace = interlace == renderer::Interlace::Frame ? gs::Interlace::Frame : gs::Interlace::Field;

            EMBER_CHECK_EQ(static_cast<u32>(renderer::console_canvas_size(display).width), gs::display_width(mode));
            EMBER_CHECK_EQ(static_cast<u32>(renderer::console_canvas_size(display).height), gs::visible_lines(mode));
        }
    }

    renderer::DisplayConfig progressive;
    progressive.output = renderer::VideoOutput::Progressive480;
    progressive.interlace = renderer::Interlace::Frame;

    gs::DisplayMode mode;
    mode.standard = gs::Standard::Ntsc;
    mode.output = gs::Output::Progressive480;
    mode.interlace = gs::Interlace::Frame;
    EMBER_CHECK_EQ(static_cast<u32>(renderer::console_canvas_size(progressive).height), gs::visible_lines(mode));

    // The HD canvases are the GS layer's buffers: 1280x720, and 1080i's two 1920x512 fields.
    const std::pair<renderer::VideoOutput, gs::Output> hd[] = {
        { renderer::VideoOutput::Progressive720, gs::Output::Progressive720 },
        { renderer::VideoOutput::Interlaced1080, gs::Output::Interlaced1080 },
    };
    for (const auto& [output, gs_output] : hd)
    {
        renderer::DisplayConfig display;
        display.output = output;
        gs::DisplayMode hd_mode;
        hd_mode.standard = gs::Standard::Ntsc;
        hd_mode.output = gs_output;
        EMBER_CHECK_EQ(static_cast<u32>(renderer::console_canvas_size(display).width), gs::display_width(hd_mode));
        EMBER_CHECK_EQ(static_cast<u32>(renderer::console_canvas_size(display).height), gs::visible_lines(hd_mode));
    }
}

EMBER_TEST(Display, ParsesPcResolution)
{
    renderer::DisplayConfig display;

    EMBER_CHECK(renderer::parse_pc_resolution("window", display));
    EMBER_CHECK(display.pc_resolution == renderer::PcResolution::Window);

    EMBER_CHECK(renderer::parse_pc_resolution("1920x1080", display));
    EMBER_CHECK(display.pc_resolution == renderer::PcResolution::Fixed);
    EMBER_CHECK_EQ(display.pc_width, 1920);
    EMBER_CHECK_EQ(display.pc_height, 1080);

    EMBER_CHECK(renderer::parse_pc_resolution("16x8192", display));
    EMBER_CHECK_EQ(display.pc_width, 16);
    EMBER_CHECK_EQ(display.pc_height, 8192);

    EMBER_CHECK(renderer::parse_pc_resolution("console", display));
    EMBER_CHECK(display.pc_resolution == renderer::PcResolution::Console);
}

EMBER_TEST(Display, RejectsBadPcResolutions)
{
    const char* const bad[] = { nullptr,   "",       "Window",   "640",      "640x",     "x480",         "640x480x2",
                                "640*480", "15x480", "640x8193", "-640x480", "640 x480", "99999999999x1" };

    for (const char* text : bad)
    {
        renderer::DisplayConfig display;
        display.pc_resolution = renderer::PcResolution::Window;
        display.pc_width = 7;

        EMBER_CHECK(!renderer::parse_pc_resolution(text, display));
        EMBER_CHECK(display.pc_resolution == renderer::PcResolution::Window); // unchanged
        EMBER_CHECK_EQ(display.pc_width, 7);
    }
}
