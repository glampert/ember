// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: run.cpp
// Brief: The game loop: window and renderer setup, then update/render once per frame until the
//        game quits, then shutdown in reverse order.
//
// The window and renderer come up before the IOP boots, so the PS2 shows the splash through the
// IOP reset, the driver starts and Game::init. --capture N,M writes frames N and M to
// user/captures/capture-N.png; --capture-splash writes the splash to
// user/captures/capture-splash.png.
// ================================================================================================

#include "ember/engine/game/game.hpp"

#include "ember/engine/config.hpp"
#include "ember/engine/debug/crash.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/profile/frame_log.hpp"
#include "ember/engine/profile/frame_profiler.hpp"
#include "ember/engine/renderer/display.hpp"
#include "ember/engine/renderer/image.hpp"
#include "ember/engine/renderer/render_assets.hpp"
#include "ember/engine/sys/appender.hpp"
#include "ember/engine/sys/boot.hpp"
#include "ember/engine/sys/cmdline.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/sys/fs/async_reader.hpp"
#include "ember/engine/sys/fs/memory_card.hpp"
#include "ember/engine/sys/window.hpp"

#include <cstdio>
#include <cstring>

namespace ember::game
{
namespace
{

constexpr f32 kFixedFrameSeconds = 1.0f / 60.0f;

static sys::Window s_window;
static renderer::Renderer s_renderer;
static assets::AssetManager s_assets;

// Game::input_hook's default: no input.
static InputHook s_no_input;

// --capture's frames, in the order given.
constexpr u32 kMaxCaptureFrames = 16;

struct CaptureList
{
    u32 frames[kMaxCaptureFrames] = {};
    u32 count = 0;

    bool contains(u32 frame) const
    {
        for (u32 i = 0; i < count; ++i)
        {
            if (frames[i] == frame)
            {
                return true;
            }
        }
        return false;
    }
};

// "60,120": decimal frame numbers separated by commas.
CaptureList parse_capture_frames(const char* text)
{
    CaptureList list;
    if (text == nullptr)
    {
        return list;
    }

    u32 value = 0;
    bool digits = false;
    for (const char* c = text;; ++c)
    {
        if (*c >= '0' && *c <= '9')
        {
            value = value * 10 + static_cast<u32>(*c - '0');
            digits = true;
            continue;
        }

        if (digits && list.count < kMaxCaptureFrames)
        {
            list.frames[list.count++] = value;
        }
        value = 0;
        digits = false;

        if (*c != ',')
        {
            if (*c != '\0')
            {
                log::warning(log::Channel::Game, "--capture takes frame numbers separated by commas: %s", text);
            }
            break;
        }
    }
    return list;
}

bool flag_is(const char* value, const char* name)
{
    return std::strcmp(value, name) == 0;
}

// --video, --interlace, --frame-format, --depth and --pc-resolution over the game's display.
void apply_display_flags(renderer::DisplayConfig& display)
{
    using namespace renderer;

    if (const char* video = sys::cmdline::flag_value("--video"); video != nullptr)
    {
        if (flag_is(video, "480p"))
        {
            display.output = VideoOutput::Progressive480;
            display.interlace = Interlace::Frame;
        }
        else if (flag_is(video, "720p") || flag_is(video, "1080i"))
        {
            // The only layout that fits (D-72): 16/16 without depth, in FRAME mode.
            display.output = flag_is(video, "720p") ? VideoOutput::Progressive720 : VideoOutput::Interlaced1080;
            display.interlace = Interlace::Frame;
            display.frame_format = FrameFormat::Color16;
            display.depth_format = DepthFormat::None;
        }
        else if (flag_is(video, "ntsc") || flag_is(video, "pal") || flag_is(video, "auto"))
        {
            display.output = VideoOutput::Interlaced;
            display.standard = flag_is(video, "ntsc")  ? VideoStandard::Ntsc
                               : flag_is(video, "pal") ? VideoStandard::Pal
                                                       : VideoStandard::Auto;
        }
        else
        {
            log::warning(log::Channel::Game, "--video takes auto, ntsc, pal, 480p, 720p or 1080i, not %s", video);
        }
    }

    if (const char* interlace = sys::cmdline::flag_value("--interlace"); interlace != nullptr)
    {
        if (flag_is(interlace, "field") || flag_is(interlace, "frame"))
        {
            display.interlace = flag_is(interlace, "frame") ? Interlace::Frame : Interlace::Field;
        }
        else
        {
            log::warning(log::Channel::Game, "--interlace takes field or frame, not %s", interlace);
        }
    }

    if (const char* format = sys::cmdline::flag_value("--frame-format"); format != nullptr)
    {
        if (flag_is(format, "32") || flag_is(format, "32-16") || flag_is(format, "16"))
        {
            display.frame_format = flag_is(format, "32")      ? FrameFormat::Color32
                                   : flag_is(format, "32-16") ? FrameFormat::Color32Display16
                                                              : FrameFormat::Color16;
        }
        else
        {
            log::warning(log::Channel::Game, "--frame-format takes 32, 32-16 or 16, not %s", format);
        }
    }

    if (const char* depth = sys::cmdline::flag_value("--depth"); depth != nullptr)
    {
        if (flag_is(depth, "16") || flag_is(depth, "32") || flag_is(depth, "none"))
        {
            display.depth_format = flag_is(depth, "32")     ? DepthFormat::Depth32
                                   : flag_is(depth, "none") ? DepthFormat::None
                                                            : DepthFormat::Depth16;
        }
        else
        {
            log::warning(log::Channel::Game, "--depth takes 16, 32 or none, not %s", depth);
        }
    }

    if (const char* resolution = sys::cmdline::flag_value("--pc-resolution"); resolution != nullptr)
    {
        if (!parse_pc_resolution(resolution, display))
        {
            log::warning(log::Channel::Game, "--pc-resolution takes console, window or <width>x<height>, not %s",
                         resolution);
        }
    }
}

// --gpu-validation on|off over the game's (and the build's) default.
bool gpu_validation_flag(bool fallback)
{
    const char* value = sys::cmdline::flag_value("--gpu-validation");
    if (value == nullptr)
    {
        return fallback;
    }

    if (flag_is(value, "on") || flag_is(value, "off"))
    {
        return flag_is(value, "on");
    }

    log::warning(log::Channel::Game, "--gpu-validation takes on or off, not %s", value);
    return fallback;
}

// Writes and frees a capture taken this frame.
void write_capture(renderer::Image& image, const char* name)
{
    if (image.valid())
    {
        char file_name[32];
        std::snprintf(file_name, sizeof(file_name), "capture-%s", name);
        renderer::write_capture(image, file_name);
    }
    else
    {
        log::warning(log::Channel::Game, "Capture %s failed", name);
    }
    image.reset();
}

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

    {
        // The window and renderer before the IOP boots: nothing in them needs the IOP or user/, and
        // the PS2 shows the splash from here until the first frame.
        sys::WindowConfig window_config;
        window_config.title = config.title;
        window_config.width = config.width;
        window_config.height = config.height;
        if (!s_window.init(window_config))
        {
            log::error(log::Channel::Game, "Window failed to open");
            sys::fs::end_log_file();
            return 1;
        }

        renderer::Config renderer_config;
        renderer_config.width = config.width;
        renderer_config.height = config.height;
        renderer_config.display = config.display;
        renderer_config.splash = config.splash;
        renderer_config.gpu_validation = gpu_validation_flag(config.gpu_validation);
        renderer_config.pipelined_frames = config.pipelined_frames && !sys::cmdline::has_flag("--serial-frames");
        apply_display_flags(renderer_config.display);
        if (!s_renderer.init(renderer_config, s_window))
        {
            log::error(log::Channel::Game, "Renderer failed to initialize");
            s_window.shutdown();
            sys::fs::end_log_file();
            return 1;
        }

        // Puts the splash on screen now: a macOS window shows its contents only once its events
        // run, and the game loop is still a boot and Game::init away.
        s_window.poll_events();
    }

    // Read back now, written once user/ is mounted.
    renderer::Image splash_capture;
    const bool capture_splash = sys::cmdline::has_flag("--capture-splash");
    if (capture_splash && !s_renderer.capture_displayed(splash_capture))
    {
        log::warning(log::Channel::Game, "--capture-splash: the splash could not be read back");
    }

    // The IOP on the PS2: its drivers before anything reads a file.
    if (!sys::boot(argc, argv))
    {
        log::error(log::Channel::Game, "Boot failed");
        splash_capture.reset();
        s_renderer.shutdown();
        s_window.shutdown();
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
        // --user-root: user/ in a folder of the caller's choosing (PC; ember-run's run folder).
        fs_config.user_root = sys::cmdline::flag_value("--user-root");
        sys::fs::init(fs_config);
        if (config.memory_cards)
        {
            sys::fs::start_memory_cards();
        }

        if (capture_splash && splash_capture.valid())
        {
            write_capture(splash_capture, "splash");
        }
    }

    // The engine's loader, then the asset manager that reads through it (D-68).
    if (config.async_reader.enabled || config.assets.enabled)
    {
        EMBER_VERIFY_MSG(sys::fs::init_async_reader(config.async_reader.max_requests, config.async_reader.max_files),
                         "The engine's background loader did not start");
    }

    if (config.assets.enabled)
    {
        EMBER_VERIFY_MSG(s_assets.init(config.assets, sys::fs::async_reader()), "The asset manager did not start");
        renderer::register_asset_loaders(s_assets, s_renderer);
        if (sys::cmdline::has_flag("--smoketest"))
        {
            s_assets.set_mode(assets::Mode::BlockingAtFence);
        }
        game.m_assets = &s_assets;
    }

    const CaptureList captures = parse_capture_frames(sys::cmdline::flag_value("--capture"));
    const bool show_stats = config.show_stats || sys::cmdline::has_flag("--stats");
    renderer::Image frame_capture;

    int exit_code = 0;
    u32 frame_index = 0;
    profile::FrameProfiler& profiler = profile::frame_profiler();
    profile::FrameLog& frame_log = profile::frame_log();

    InputHook& input = game.input_hook();
    game.m_renderer = &s_renderer;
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

        // The splash's minimum time on screen, counted from when it appeared.
        s_renderer.hold_splash(sys::cmdline::flag_u32("--splash-ms", config.splash_min_ms));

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

                if (s_assets.initialized())
                {
                    EMBER_PROFILE_SCOPE("assets");
                    s_assets.update();
                }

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

                if (show_stats)
                {
                    renderer::draw_stats(s_renderer.canvas(), s_renderer.debug_font(), s_renderer.stats(),
                                         { 8.0f, 8.0f });
                }
            }

            const bool capture = captures.contains(frame_index);
            if (capture)
            {
                s_renderer.request_capture(frame_capture);
            }

            {
                EMBER_PROFILE_SCOPE("present"); // the PS2 waits for vsync in here
                s_renderer.end_frame();
            }

            if (capture)
            {
                char name[16];
                std::snprintf(name, sizeof(name), "%u", frame_index);
                write_capture(frame_capture, name);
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
        if (exit_code == 0)
        {
            exit_code = game.exit_code();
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

    // Assets before the renderer: loaders of GPU assets free through it (textures).
    s_assets.shutdown();
    game.m_assets = nullptr;
    sys::fs::shutdown_async_reader();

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
