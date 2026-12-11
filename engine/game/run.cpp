// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: run.cpp
// Brief: The game loop: window and renderer setup, then update/render once per frame until the
//        game quits, then shutdown in reverse order.
// ================================================================================================

#include "ember/engine/game/game.hpp"

#include "ember/engine/config.hpp"
#include "ember/engine/debug/crash.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/profile/frame_log.hpp"
#include "ember/engine/profile/frame_profiler.hpp"
#include "ember/engine/sys/appender.hpp"
#include "ember/engine/sys/boot.hpp"
#include "ember/engine/sys/cmdline.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/sys/fs/memory_card.hpp"
#include "ember/engine/sys/window.hpp"

namespace ember::game
{
namespace
{

constexpr f32 kFixedFrameSeconds = 1.0f / 60.0f;

static sys::Window s_window;
static renderer::Renderer s_renderer;

// Game::input_hook's default: no input.
static InputHook s_no_input;

} // namespace

InputHook& Game::input_hook()
{
    return s_no_input;
}

int run(Game& game, int argc, char** argv)
{
    // First, so a fault anywhere after it is reported.
    debug::install_crash_handlers();
    mem::enter_main();
    sys::cmdline::init(argc, argv);

    const mem::LedgerSnapshot baseline = mem::ledger_snapshot();
    const u32 max_frames = sys::cmdline::flag_u32("--frames", 0);
    const Config config = game.config();

    // Before the boot, so the file gets the boot's lines once user/ is mounted.
    if (config.log_file || sys::cmdline::has_flag("--log-file"))
    {
        sys::fs::begin_log_file(config.log_file_name);
    }

    // The IOP on the PS2: its drivers before anything reads a file.
    if (!sys::boot(argc, argv))
    {
        log::error(log::Channel::Game, "Boot failed");
        sys::fs::end_log_file();
        return 1;
    }

    log::info(log::Channel::Game, "Hello from Ember! (%s, %s)", kPlatformName, kBuildConfigName);

    {
        sys::fs::Config fs_config;
        // --data-probe replaces the game's probe: a test drive image's marker file.
        const char* probe_override = sys::cmdline::flag_value("--data-probe");
        fs_config.data_probe = probe_override != nullptr ? probe_override : config.data_probe;
        fs_config.user_folder = config.user_folder != nullptr ? config.user_folder : config.title;
        sys::fs::init(fs_config);
        if (config.memory_cards)
        {
            sys::fs::start_memory_cards();
        }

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
    profile::FrameLog& frame_log = profile::frame_log();

    InputHook& input = game.input_hook();
    const bool game_started = game.init();
    const bool input_started = game_started && input.start();
    if (game_started && !input_started)
    {
        log::error(log::Channel::Game, "Input recording or playback did not start");
        game.shutdown();
        exit_code = 1;
    }
    else if (input_started)
    {
        // Subsystems started their embedded IOP modules in init.
        sys::release_boot_data();

        // --frame-log user/frames.eflg: one binary row a frame (Debug and Profile builds).
        if (const char* frame_log_path = sys::cmdline::flag_value("--frame-log"); frame_log_path != nullptr)
        {
            const u32 kib = sys::cmdline::flag_u32("--frame-log-kib", profile::FrameLog::kDefaultBufferKib);
            if (!frame_log.start(frame_log_path, kib, frame_index))
            {
                log::warning(log::Channel::Game, "Frame log %s did not start%s", frame_log_path,
                             EMBER_ENABLE_PROFILER ? "" : " (it needs a Debug or Profile build)");
            }
        }

        while (!game.quit_requested() && !s_window.close_requested() && (max_frames == 0 || frame_index < max_frames))
        {
            profiler.begin_frame(frame_index);

            bool playback_ended = false;
            {
                EMBER_PROFILE_SCOPE("update");
                mem::check_stack();
                s_window.poll_events();

                // The game's input: its devices updated, recorded or played back.
                playback_ended = !input.begin_frame(frame_index);
                if (!playback_ended)
                {
                    FrameInfo frame;
                    frame.index = frame_index;
                    frame.dt = kFixedFrameSeconds;
                    game.update(frame);
                    input.end_frame(frame_index, game.state_hash());
                }
            }

            if (playback_ended)
            {
                profiler.end_frame();
                frame_log.end_frame(profiler.last_frame());
                break;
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
            frame_log.end_frame(profiler.last_frame());

            // The log file's and the frame log's flushes the interval made due.
            sys::update_appenders();
            ++frame_index;
        }

        frame_log.stop();

        // A recording written, a playback's verdict: its exit code when nothing else failed.
        exit_code = input.stop();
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

    sys::fs::settle_memory_cards(); // before "Goodbye": PCSX2 holds a card written in the last 5s busy
    sys::fs::shutdown();            // the log file keeps its own path until end_log_file()

    // Full shutdown returns every ledger to where main started (memory.md).
    mem::Tag changed = mem::kInvalidTag;

    if (!mem::ledgers_equal(baseline, mem::ledger_snapshot(), &changed))
    {
        log::error(log::Channel::Mem, "Heap ledger %s did not return to its start value at shutdown",
                   changed == mem::kInvalidTag ? "total" : mem::tag_name(changed));
        mem::log_ledgers("Heap at exit");
    }

    log::info(log::Channel::Game, "Goodbye (exit code %d)", exit_code);

    // After the last line, so the log file has it.
    sys::fs::end_log_file();
    return exit_code;
}

} // namespace ember::game
