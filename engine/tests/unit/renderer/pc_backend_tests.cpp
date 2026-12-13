// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: pc_backend_tests.cpp
// Brief: The PC renderer backend run headless (a sys::Window never initialized): a frame's
//        capture, the drawing size of each PcResolution and display change, and the splash,
//        compared whole with its own data expanded on the CPU. Each test logs a skip and passes
//        when no Vulkan device is found; with the validation layer loaded, none may report.
// ================================================================================================

#include "ember/engine/log.hpp"
#include "ember/engine/pc/gfx/vk/device.hpp"
#include "ember/engine/pc/gfx/vk/pixels.hpp"
#include "ember/engine/renderer/renderer.hpp"
#include "ember/engine/renderer/splash.hpp"
#include "ember/engine/sys/window.hpp"
#include "ember/engine/test/test.hpp"

#include "splash/ember.splash.hpp"

using namespace ember;

namespace
{

// Static: a Renderer holds a frame's canvas. The window stays uninitialized: headless.
static renderer::Renderer s_renderer;
static sys::Window s_window;

// -1 until asked, then whether a headless Vulkan device comes up.
static int s_gpu = -1;

bool gpu_available(const char* test)
{
    if (s_gpu < 0)
    {
        gfx::vk::Device device;
        s_gpu = device.init(gfx::vk::DeviceConfig{}) ? 1 : 0;
        device.shutdown();
    }

    if (s_gpu == 0)
    {
        log::info(log::Channel::Renderer, "%s: skip: no Vulkan device", test);
    }
    return s_gpu == 1;
}

renderer::Config headless_config()
{
    renderer::Config config;
    config.gpu_validation = true;
    return config;
}

bool pixel_is(const renderer::Image& image, u32 x, u32 y, Color color)
{
    const u8* pixel = image.pixels().data() + (static_cast<usize>(y) * image.width + x) * 3;
    return pixel[0] == color.r && pixel[1] == color.g && pixel[2] == color.b;
}

// One frame with `vertices`, captured.
void draw_and_capture(std::span<const renderer::CanvasVertex> vertices, Color clear, renderer::Image& out)
{
    s_renderer.begin_frame();
    s_renderer.set_clear_color(clear);
    s_renderer.canvas().triangles(vertices);
    s_renderer.request_capture(out);
    s_renderer.end_frame();
}

} // namespace

EMBER_TEST(PcBackend, CapturesAFrame)
{
    if (!gpu_available("PcBackend.CapturesAFrame"))
    {
        return;
    }
    const u32 messages = gfx::vk::validation_message_count();

    EMBER_REQUIRE(s_renderer.init(headless_config(), s_window));
    EMBER_CHECK_EQ(s_renderer.width(), 640);
    EMBER_CHECK_EQ(s_renderer.height(), 448);

    const Color red = Color::opaque(255, 0, 0);
    const Color clear = Color::opaque(32, 32, 64);
    const renderer::CanvasVertex triangle[] = {
        { { 100.0f, 100.0f }, red },
        { { 300.0f, 100.0f }, red },
        { { 100.0f, 300.0f }, red },
    };

    renderer::Image capture;
    draw_and_capture(triangle, clear, capture);

    // No early return while the renderer is up: its Vulkan objects assert they were released.
    EMBER_CHECK(capture.valid());
    if (capture.valid())
    {
        EMBER_CHECK_EQ(capture.width, 640u);
        EMBER_CHECK_EQ(capture.height, 448u);
        EMBER_CHECK(pixel_is(capture, 0, 0, clear));
        EMBER_CHECK(pixel_is(capture, 639, 447, clear));
        EMBER_CHECK(pixel_is(capture, 150, 150, red));
        EMBER_CHECK(pixel_is(capture, 290, 290, clear)); // past the hypotenuse
    }

    capture.reset();
    s_renderer.shutdown();
    EMBER_CHECK_EQ(gfx::vk::validation_message_count(), messages);
}

EMBER_TEST(PcBackend, DrawingSizeFollowsTheDisplay)
{
    if (!gpu_available("PcBackend.DrawingSizeFollowsTheDisplay"))
    {
        return;
    }
    const u32 messages = gfx::vk::validation_message_count();

    renderer::Config config = headless_config();
    config.display.pc_resolution = renderer::PcResolution::Fixed;
    config.display.pc_width = 320;
    config.display.pc_height = 200;
    EMBER_REQUIRE(s_renderer.init(config, s_window));
    EMBER_CHECK_EQ(s_renderer.width(), 320);
    EMBER_CHECK_EQ(s_renderer.height(), 200);

    const Color clear = Color::opaque(10, 200, 30);
    renderer::Image capture;
    draw_and_capture({}, clear, capture);
    EMBER_CHECK_EQ(capture.width, 320u);
    EMBER_CHECK_EQ(capture.height, 200u);
    EMBER_CHECK(pixel_is(capture, 319, 199, clear));

    // PAL at the console's size, with a 32-bit depth buffer: from the next frame.
    renderer::DisplayConfig pal;
    pal.standard = renderer::VideoStandard::Pal;
    pal.depth_format = renderer::DepthFormat::Depth32;
    EMBER_CHECK(s_renderer.set_display(pal));
    draw_and_capture({}, clear, capture);
    EMBER_CHECK_EQ(s_renderer.width(), 640);
    EMBER_CHECK_EQ(s_renderer.height(), 512);
    EMBER_CHECK_EQ(capture.width, 640u);
    EMBER_CHECK_EQ(capture.height, 512u);
    EMBER_CHECK(pixel_is(capture, 639, 511, clear));

    // Headless, the window's size is the configured one.
    renderer::DisplayConfig window = pal;
    window.pc_resolution = renderer::PcResolution::Window;
    EMBER_CHECK(s_renderer.set_display(window));
    draw_and_capture({}, clear, capture);
    EMBER_CHECK_EQ(capture.width, static_cast<u32>(config.width));
    EMBER_CHECK_EQ(capture.height, static_cast<u32>(config.height));

    capture.reset();
    s_renderer.shutdown();
    EMBER_CHECK_EQ(gfx::vk::validation_message_count(), messages);
}

// What init draws, read back outside a frame, against kEmber expanded on the CPU: the background,
// and the 512x192 image centred at 1:1, its palette read through CSM1. Nearest sampling at 1:1 is
// exact, so every pixel must match.
EMBER_TEST(PcBackend, SplashMatchesItsData)
{
    if (!gpu_available("PcBackend.SplashMatchesItsData"))
    {
        return;
    }
    const u32 messages = gfx::vk::validation_message_count();

    EMBER_REQUIRE(s_renderer.init(headless_config(), s_window));

    // No early return while the renderer is up: its Vulkan objects assert they were released.
    renderer::Image capture;
    const bool captured = s_renderer.capture_displayed(capture);
    EMBER_CHECK(captured);
    EMBER_CHECK_EQ(capture.width, 640u);
    EMBER_CHECK_EQ(capture.height, 448u);

    const renderer::SplashImage& splash = splash::kEmber;
    constexpr u32 kLeft = (640 - renderer::kSplashWidth) / 2;
    constexpr u32 kTop = (448 - renderer::kSplashHeight) / 2;

    u32 mismatches = captured ? 0u : 1u;
    for (u32 y = 0; captured && y < capture.height; ++y)
    {
        for (u32 x = 0; x < capture.width; ++x)
        {
            Color expected = splash.background;
            if (x >= kLeft && x < kLeft + renderer::kSplashWidth && y >= kTop && y < kTop + renderer::kSplashHeight)
            {
                const u8 index = splash.indices[(y - kTop) * renderer::kSplashWidth + (x - kLeft)];
                const u32 colour = splash.palette[gfx::vk::csm1_index(index)];
                expected =
                    Color::opaque(static_cast<u8>(colour), static_cast<u8>(colour >> 8), static_cast<u8>(colour >> 16));
            }

            mismatches += pixel_is(capture, x, y, expected) ? 0u : 1u;
        }
    }
    EMBER_CHECK_EQ(mismatches, 0u);

    capture.reset();
    s_renderer.shutdown();
    EMBER_CHECK_EQ(gfx::vk::validation_message_count(), messages);
}
