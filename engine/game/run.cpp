// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: run.cpp
// Brief: The game loop: window and renderer setup, then update/render once per frame until the
//        game quits, then shutdown in reverse order.
// ================================================================================================

#include "ember/engine/game/game.hpp"

#include "ember/engine/config.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/profile/frame_profiler.hpp"
#include "ember/engine/sys/boot.hpp"
#include "ember/engine/sys/window.hpp"

#include <cstdlib>
#include <cstring>

namespace ember::game
{
namespace
{

constexpr f32 kFixedFrameSeconds = 1.0f / 60.0f;

static sys::Window s_window;
static renderer::Renderer s_renderer;

} // namespace

namespace detail
{

u32 parse_max_frames(int argc, const char* const* argv)
{
    u32 max_frames = 0;

    // From argv[0]: PCSX2's -gameargs passes the arguments with no program name first.
    for (int i = 0; i + 1 < argc; ++i)
    {
        if (std::strcmp(argv[i], "--frames") == 0)
        {
            max_frames = static_cast<u32>(std::strtoul(argv[i + 1], nullptr, 10));
        }
    }

    return max_frames;
}

} // namespace detail

int run(Game& game, int argc, char** argv)
{
    mem::enter_main();

    const mem::LedgerSnapshot baseline = mem::ledger_snapshot();
    const u32 max_frames = detail::parse_max_frames(argc, argv);

    // The IOP on the PS2: its drivers before anything reads a file.
    if (!sys::boot(argc, argv))
    {
        log::error(log::Channel::Game, "Boot failed");
        return 1;
    }

    log::info(log::Channel::Game, "Hello from Ember! (%s, %s)", kPlatformName, kBuildConfigName);

    {
        const Config config = game.config();

        sys::WindowConfig window_config;
        window_config.title = config.title;
        window_config.width = config.width;
        window_config.height = config.height;
        if (!s_window.init(window_config))
        {
            log::error(log::Channel::Game, "Window failed to open");
            return 1;
        }

        renderer::Config renderer_config;
        renderer_config.width = config.width;
        renderer_config.height = config.height;
        if (!s_renderer.init(renderer_config, s_window))
        {
            log::error(log::Channel::Game, "Renderer failed to initialize");
            s_window.shutdown();
            return 1;
        }
    }

    int exit_code = 0;
    u32 frame_index = 0;
    profile::FrameProfiler& profiler = profile::frame_profiler();

    if (game.init())
    {
        // Subsystems started their embedded IOP modules in init.
        sys::release_boot_data();

        while (!game.quit_requested() && !s_window.close_requested() && (max_frames == 0 || frame_index < max_frames))
        {
            profiler.begin_frame(frame_index);

            {
                EMBER_PROFILE_SCOPE("update");
                mem::check_stack();
                s_window.poll_events();

                FrameInfo frame;
                frame.index = frame_index;
                frame.dt = kFixedFrameSeconds;
                game.update(frame);
            }

            {
                EMBER_PROFILE_SCOPE("render");
                s_renderer.begin_frame();
                game.render(s_renderer);
            }

            {
                EMBER_PROFILE_SCOPE("present"); // the PS2 waits for vsync in here
                s_renderer.end_frame();
            }

            profiler.end_frame();
            ++frame_index;
        }

        game.shutdown();
    }
    else
    {
        log::error(log::Channel::Game, "Game init failed");
        exit_code = 1;
    }

    // Tools rely on this line (game.md); the profiler report follows it in profiler builds.
    log::info(log::Channel::Game, "Ran %u frames", frame_index);
    profile::log_report(profiler);

    s_renderer.shutdown();
    s_window.shutdown();

    // Full shutdown returns every ledger to where main started (memory.md).
    mem::Tag changed = mem::kInvalidTag;

    if (!mem::ledgers_equal(baseline, mem::ledger_snapshot(), &changed))
    {
        log::error(log::Channel::Mem, "Heap ledger %s did not return to its start value at shutdown",
                   changed == mem::kInvalidTag ? "total" : mem::tag_name(changed));
        mem::log_ledgers("Heap at exit");
    }

    log::info(log::Channel::Game, "Goodbye (exit code %d)", exit_code);
    return exit_code;
}

} // namespace ember::game
