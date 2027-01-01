// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: display-test: the M3 display mode matrix and capture compare. Draws a pattern of flat
//        rectangles and switches through every display mode, reading each back from VRAM.
//
//   ember-run run build/ps2-debug/bin/display-test.elf -- --cycle 60 --verify
//   build/pc-debug/bin/display-test --cycle 60 --verify
//
//   --cycle N   frames each mode is shown (default 90)
//   --verify    captures every mode once it has settled and compares the whole picture with the
//               pattern computed here: each pixel must match the colour under it, or under a
//               neighbouring pixel on a rectangle's edge, within the format's pixel model (16-bit
//               buffers: 5 bits a channel plus the dither, 12 levels; 32-bit: 3 levels). Logs
//               "display-test: <mode> PASS|FAIL", then the verdict, and exits 1 on any failure.
//               A failing capture is written to user/captures/display-test-<n>.png.
//   --save      writes every capture, failing or not.
//
// The matrix: NTSC and PAL in FIELD and FRAME mode, and 480p, each with 32/32 (Z16 and Z32),
// 32/16 (Z16 and Z32) and 16/16 (Z16): 25 modes; then 720p and 1080i, 16/16 without depth (the one
// layout that fits them, D-72): 27. 16/16 with Z32 is checked to be refused. The PC draws each entry
// at the mode's canvas size (640x448, 640x512, 640x480, 1280x720, 1920x1024) with its depth
// format, always in 32-bit colour, and accepts every pair (D-57). A capture proves the buffer's
// contents (1080i's is a 1920x512 field); DISPLAY's position, magnification and the flicker filter
// need eyes (and the digital modes a component or HDMI cable on a console).
// ================================================================================================

#include "ember/engine/game/game.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/renderer/image.hpp"
#include "ember/engine/sys/cmdline.hpp"

#include <cstdio>

using namespace ember;

namespace
{

using renderer::DepthFormat;
using renderer::DisplayConfig;
using renderer::FrameFormat;
using renderer::Interlace;
using renderer::VideoOutput;
using renderer::VideoStandard;

constexpr u32 kSdModes = 25;
constexpr u32 kModeCount = kSdModes + 2; // and 720p, 1080i
constexpr u32 kMaxRects = 40;

struct Rect
{
    u32 x0;
    u32 y0;
    u32 x1; // exclusive
    u32 y1;
    Color color;
};

constexpr Color kBackground = Color::opaque(32, 32, 32);

const char* output_name(const DisplayConfig& display)
{
    if (display.output == VideoOutput::Progressive480)
    {
        return "480p";
    }
    if (display.output == VideoOutput::Progressive720)
    {
        return "720p";
    }
    if (display.output == VideoOutput::Interlaced1080)
    {
        return "1080i";
    }
    const bool pal = display.standard == VideoStandard::Pal;
    if (display.interlace == Interlace::Field)
    {
        return pal ? "PAL FIELD" : "NTSC FIELD";
    }
    return pal ? "PAL FRAME" : "NTSC FRAME";
}

const char* format_name(const DisplayConfig& display)
{
    if (display.depth_format == DepthFormat::None)
    {
        return display.frame_format == FrameFormat::Color16 ? "16/16 no depth" : "32-bit no depth";
    }
    const bool deep = display.depth_format == DepthFormat::Depth32;
    switch (display.frame_format)
    {
    case FrameFormat::Color32: return deep ? "32/32 Z32" : "32/32 Z16";
    case FrameFormat::Color32Display16: return deep ? "32/16 Z32" : "32/16 Z16";
    case FrameFormat::Color16: return deep ? "16/16 Z32" : "16/16 Z16";
    }
    return "?";
}

DisplayConfig mode_at(u32 index)
{
    // The HD modes, after the standard-definition matrix.
    if (index >= kSdModes)
    {
        DisplayConfig display;
        display.output = index == kSdModes ? VideoOutput::Progressive720 : VideoOutput::Interlaced1080;
        display.standard = VideoStandard::Ntsc;
        display.interlace = Interlace::Frame;
        display.frame_format = FrameFormat::Color16;
        display.depth_format = DepthFormat::None;
        return display;
    }

    struct Output
    {
        VideoOutput output;
        VideoStandard standard;
        Interlace interlace;
    };
    struct Format
    {
        FrameFormat frame;
        DepthFormat depth;
    };

    constexpr Output kOutputs[5] = {
        { VideoOutput::Interlaced, VideoStandard::Ntsc, Interlace::Field },
        { VideoOutput::Interlaced, VideoStandard::Ntsc, Interlace::Frame },
        { VideoOutput::Interlaced, VideoStandard::Pal, Interlace::Field },
        { VideoOutput::Interlaced, VideoStandard::Pal, Interlace::Frame },
        { VideoOutput::Progressive480, VideoStandard::Ntsc, Interlace::Frame },
    };
    constexpr Format kFormats[5] = {
        { FrameFormat::Color32, DepthFormat::Depth16 },
        { FrameFormat::Color32, DepthFormat::Depth32 },
        { FrameFormat::Color32Display16, DepthFormat::Depth16 },
        { FrameFormat::Color32Display16, DepthFormat::Depth32 },
        { FrameFormat::Color16, DepthFormat::Depth16 },
    };

    const Output& output = kOutputs[index / 5];
    const Format& format = kFormats[index % 5];

    DisplayConfig display;
    display.output = output.output;
    display.standard = output.standard;
    display.interlace = output.interlace;
    display.frame_format = format.frame;
    display.depth_format = format.depth;
    return display;
}

// A pattern edge: always on an even line, so a FRAME mode buffer (every other line) has it on a
// whole row. An odd one lands half a row in, where the GS (pixel centres on whole coordinates) and
// Vulkan (centres at +0.5) round differently and two edges a line apart open a row between them
// (PAL's 512 / 20 = 25 did).
u32 at(u32 size, u32 numerator, u32 denominator)
{
    return (size * numerator / denominator) & ~1u;
}

} // namespace

class DisplayTest final : public game::Game
{
public:
    game::Config config() const override
    {
        game::Config config;
        config.title = "Ember: display-test";
        config.width = 640;
        config.height = 448;
        config.user_folder = "display-test"; // PC: where captures go
        return config;
    }

    bool init() override
    {
        m_cycle = sys::cmdline::flag_u32("--cycle", 90);
        m_verify = sys::cmdline::has_flag("--verify");
        m_save = sys::cmdline::has_flag("--save");
        if (m_cycle < 4)
        {
            log::error(log::Channel::Game, "display-test: --cycle needs at least 4 frames a mode");
            return false;
        }
        return true;
    }

    void update(const game::FrameInfo& frame) override { m_frame = frame.index; }

    void render(renderer::Renderer& renderer) override
    {
        if (m_frame == 0)
        {
            check_refused(renderer);
        }

        // The capture the last end_frame filled.
        if (m_checking)
        {
            check_capture();
        }

        const u32 index = m_frame / m_cycle;
        const u32 offset = m_frame % m_cycle;

        if (index >= kModeCount)
        {
            finish();
        }
        else if (offset == 0)
        {
            const DisplayConfig display = mode_at(index);
            if (!renderer.set_display(display))
            {
                log::error(log::Channel::Game, "display-test: %s %s was refused", output_name(display),
                           format_name(display));
                ++m_failures;
            }
            m_display = display;
        }

        build_pattern(renderer.width(), renderer.height());
        draw_pattern(renderer);

        // Halfway through the mode, well after its restart.
        if (m_verify && index < kModeCount && offset == m_cycle / 2)
        {
            renderer.request_capture(m_capture);
            m_checking = true;
            m_capture_index = index;
            m_capture_display = m_display;
            m_pattern_width = renderer.width();
            m_pattern_height = renderer.height();
        }
    }

    void shutdown() override { m_capture.reset(); }

private:
    void check_refused(renderer::Renderer& renderer)
    {
        DisplayConfig invalid;
        invalid.frame_format = FrameFormat::Color16;
        invalid.depth_format = DepthFormat::Depth32;
        const bool accepted = renderer.set_display(invalid);
        log::info(log::Channel::Game, "display-test: 16/16 with Z32 %s",
                  accepted ? "accepted (the PC draws any pair in 32-bit colour)" : "refused");
    }

    void build_pattern(u32 width, u32 height)
    {
        m_rect_count = 0;
        const auto add = [this](u32 x0, u32 y0, u32 x1, u32 y1, Color color)
        {
            if (m_rect_count < kMaxRects)
            {
                m_rects[m_rect_count++] = { x0, y0, x1, y1, color };
            }
        };

        // Colour bars.
        constexpr Color kBars[8] = {
            Color::opaque(255, 255, 255), Color::opaque(255, 255, 0), Color::opaque(0, 255, 255),
            Color::opaque(0, 255, 0),     Color::opaque(255, 0, 255), Color::opaque(255, 0, 0),
            Color::opaque(0, 0, 255),     Color::opaque(0, 0, 0),
        };
        for (u32 i = 0; i < 8; ++i)
        {
            add(at(width, i, 8), at(height, 1, 20), at(width, i + 1, 8), at(height, 5, 20), kBars[i]);
        }

        // A grey ramp of 16 steps.
        for (u32 i = 0; i < 16; ++i)
        {
            const u8 grey = static_cast<u8>(i * 17);
            add(at(width, i, 16), at(height, 6, 20), at(width, i + 1, 16), at(height, 9, 20),
                Color::opaque(grey, grey, grey));
        }

        // A block with a block inside it.
        add(at(width, 1, 10), at(height, 11, 20), at(width, 9, 10), at(height, 18, 20), Color::opaque(200, 100, 50));
        add(at(width, 3, 10), at(height, 13, 20), at(width, 7, 10), at(height, 16, 20), Color::opaque(50, 100, 200));

        // Corner markers: the picture's edges must reach the buffer's.
        constexpr u32 kMarker = 24;
        add(0, 0, kMarker, kMarker, Color::opaque(255, 0, 0));
        add(width - kMarker, 0, width, kMarker, Color::opaque(0, 255, 0));
        add(0, height - kMarker, kMarker, height, Color::opaque(0, 0, 255));
        add(width - kMarker, height - kMarker, width, height, Color::opaque(255, 255, 255));
    }

    void draw_pattern(renderer::Renderer& renderer) const
    {
        renderer.set_clear_color(kBackground);
        for (u32 i = 0; i < m_rect_count; ++i)
        {
            const Rect& r = m_rects[i];
            const Vec2 a{ static_cast<f32>(r.x0), static_cast<f32>(r.y0) };
            const Vec2 b{ static_cast<f32>(r.x1), static_cast<f32>(r.y0) };
            const Vec2 c{ static_cast<f32>(r.x1), static_cast<f32>(r.y1) };
            const Vec2 d{ static_cast<f32>(r.x0), static_cast<f32>(r.y1) };
            const renderer::CanvasVertex vertices[6] = {
                { a, r.color }, { b, r.color }, { c, r.color }, { a, r.color }, { c, r.color }, { d, r.color },
            };
            renderer.canvas().triangles(vertices);
        }
    }

    // The colour the pattern puts at a capture pixel: the last rectangle covering it (they are
    // drawn in order), in capture pixels (a PC drawing size other than the canvas's, a FRAME mode
    // buffer half as tall).
    Color expected(u32 x, u32 y, u32 capture_width, u32 capture_height) const
    {
        Color color = kBackground;
        for (u32 i = 0; i < m_rect_count; ++i)
        {
            const Rect& r = m_rects[i];
            const u32 x0 = r.x0 * capture_width / m_pattern_width;
            const u32 x1 = r.x1 * capture_width / m_pattern_width;
            const u32 y0 = r.y0 * capture_height / m_pattern_height;
            const u32 y1 = r.y1 * capture_height / m_pattern_height;
            if (x >= x0 && x < x1 && y >= y0 && y < y1)
            {
                color = r.color;
            }
        }
        return color;
    }

    static u32 error(const u8* pixel, Color color)
    {
        const auto channel = [](u8 a, u8 b)
        {
            return a > b ? static_cast<u32>(a - b) : static_cast<u32>(b - a);
        };
        const u32 r = channel(pixel[0], color.r);
        const u32 g = channel(pixel[1], color.g);
        const u32 b = channel(pixel[2], color.b);
        const u32 rg = r > g ? r : g;
        return rg > b ? rg : b;
    }

    void check_capture()
    {
        m_checking = false;
        const char* const output = output_name(m_capture_display);
        const char* const format = format_name(m_capture_display);

        if (!m_capture.valid())
        {
            log::error(log::Channel::Game, "display-test: %s %s FAIL (no capture)", output, format);
            ++m_failures;
            return;
        }

        // 16-bit buffers keep 5 bits a channel after a dither of -4..3: up to 7 lost to the
        // truncation plus 4 from the dither, and the 5-to-8-bit expansion's rounding.
        const bool sixteen = m_capture_display.frame_format != FrameFormat::Color32;
        const u32 tolerance = sixteen ? 12u : 3u;

        const u32 width = m_capture.width;
        const u32 height = m_capture.height;
        const u8* const pixels = m_capture.rgb.get();
        u32 bad = 0;
        u32 worst = 0;
        u32 first_x = 0;
        u32 first_y = 0;

        for (u32 y = 0; y < height; ++y)
        {
            for (u32 x = 0; x < width; ++x)
            {
                const u8* const pixel = pixels + (static_cast<usize>(y) * width + x) * 3;
                u32 best = error(pixel, expected(x, y, width, height));

                // On a rectangle's edge either side's colour is right: rasterization rules differ
                // between the GS and Vulkan, and scaled buffers round edges.
                for (s32 dy = -1; dy <= 1 && best > tolerance; ++dy)
                {
                    for (s32 dx = -1; dx <= 1 && best > tolerance; ++dx)
                    {
                        const s32 nx = static_cast<s32>(x) + dx;
                        const s32 ny = static_cast<s32>(y) + dy;
                        if (nx < 0 || ny < 0 || nx >= static_cast<s32>(width) || ny >= static_cast<s32>(height))
                        {
                            continue;
                        }
                        const u32 e = error(pixel, expected(static_cast<u32>(nx), static_cast<u32>(ny), width, height));
                        best = e < best ? e : best;
                    }
                }

                if (best > tolerance)
                {
                    if (bad == 0)
                    {
                        first_x = x;
                        first_y = y;
                    }
                    ++bad;
                }
                worst = best > worst ? best : worst;
            }
        }

        const bool passed = bad == 0;
        if (passed)
        {
            log::info(log::Channel::Game, "display-test: %s %s PASS (%ux%u, worst error %u of %u)", output, format,
                      width, height, worst, tolerance);
        }
        else
        {
            const u8* const pixel = pixels + (static_cast<usize>(first_y) * width + first_x) * 3;
            const Color want = expected(first_x, first_y, width, height);
            log::error(log::Channel::Game,
                       "display-test: %s %s FAIL (%ux%u: %u pixels off by more than %u; first at %u,%u: %u,%u,%u for "
                       "%u,%u,%u)",
                       output, format, width, height, bad, tolerance, first_x, first_y, pixel[0], pixel[1], pixel[2],
                       want.r, want.g, want.b);
            ++m_failures;
        }

        if (!passed || m_save)
        {
            char name[32];
            std::snprintf(name, sizeof(name), "display-test-%u", m_capture_index);
            renderer::write_capture(m_capture, name);
        }
        m_capture.reset();
    }

    void finish()
    {
        if (quit_requested())
        {
            return;
        }

        if (!m_verify)
        {
            log::info(log::Channel::Game, "display-test: showed %u modes", kModeCount);
            request_quit();
        }
        else if (m_failures == 0)
        {
            log::info(log::Channel::Game, "display-test: PASS (%u of %u modes)", kModeCount, kModeCount);
            request_quit();
        }
        else
        {
            log::error(log::Channel::Game, "display-test: FAIL (%u of %u modes failed)", m_failures, kModeCount);
            request_quit(1);
        }
    }

    Rect m_rects[kMaxRects] = {};
    u32 m_rect_count = 0;

    renderer::Image m_capture;
    DisplayConfig m_display;
    DisplayConfig m_capture_display;
    u32 m_capture_index = 0;
    u32 m_pattern_width = 0;
    u32 m_pattern_height = 0;
    bool m_checking = false;

    u32 m_frame = 0;
    u32 m_cycle = 90;
    u32 m_failures = 0;
    bool m_verify = false;
    bool m_save = false;
};

EMBER_IMPL_GAME_MAIN(DisplayTest)
