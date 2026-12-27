// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: game.hpp
// Brief: The game framework: a game implements ember::game::Game and the engine owns main(), the
//        platform setup, the frame loop and frame pacing. Game code needs no platform code.
//
//   class MyGame final : public ember::game::Game
//   {
//       void update(const ember::game::FrameInfo& frame) override { ... }
//       void render(ember::renderer::Renderer& renderer) override { ... }
//   };
//   EMBER_IMPL_GAME_MAIN(MyGame);
//
// Each hook is one virtual call per frame (as with world::System).
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/assets/asset_manager.hpp"
#include "ember/engine/game/input_hook.hpp"
#include "ember/engine/renderer/renderer.hpp"
#include "ember/engine/types.hpp"

namespace ember::game
{

// The engine's background loader (sys::fs::async_reader(), D-68): started for a game that reads
// asynchronously itself, and always when assets are on.
struct AsyncReaderConfig
{
    bool enabled = false;
    u32 max_requests = 32;
    u32 max_files = 8;
};

struct Config
{
    const char* title = "Ember";
    u16 width = 640;
    u16 height = 448;

    // Files (engine/sys/fs.hpp). data_probe: a path under data/ ("game.epk") that marks the data
    // root; null takes the executable's folder. user_folder: PC's per-user folder for user/; null
    // uses the title.
    const char* data_probe = nullptr;
    const char* user_folder = nullptr;

    // The log file under user/ (also --log-file): every log line, written in batches by the
    // BackgroundWriter (D-54). Opt-in. Null name: "ember.log".
    bool log_file = false;
    const char* log_file_name = nullptr;

    // Memory cards (engine/sys/fs/memory_card.hpp): starts the card drivers in the boot sequence
    // and mounts mc0/ and mc1/. Opt-in: a game that never saves loads no card drivers.
    bool memory_cards = false;

    // The asset manager (engine/assets/asset_manager.hpp, D-68): packages mounted and assets
    // requested through Game::assets(), updated every frame before Game::update. Opt-in. A
    // --smoketest run loads in Mode::BlockingAtFence, so loading times never change its frames.
    assets::Config assets;
    AsyncReaderConfig async_reader;

    // The display (renderer/types.hpp, rendering.md §1.1): output, standard, interlace, frame
    // and depth formats, and the PC's drawing size. Command-line overrides: --video
    // auto|ntsc|pal|480p (480p runs in FRAME mode), --interlace field|frame, --frame-format
    // 32|32-16|16, --depth 16|32, --pc-resolution console|window|<width>x<height> (D-57).
    renderer::DisplayConfig display;

    // PC: Vulkan validation (when the layer is installed), on by default in Debug builds and off in
    // Profile and Release. Also --gpu-validation on|off. The PS2 ignores it.
    bool gpu_validation = renderer::kGpuValidationDefault;

    // PS2: pipelined frames (D-58), the EE building the next frame while the GS draws this one.
    // --serial-frames turns them off, for profiling and debugging. The PC ignores it.
    bool pipelined_frames = true;

    // The boot splash (renderer/splash.hpp, D-56), shown from before the IOP boots until the first
    // frame: nullptr is Ember's logo. splash_min_ms keeps it up at least that long (also
    // --splash-ms N); 0 shows it only while the game boots and loads.
    const renderer::SplashImage* splash = nullptr;
    u32 splash_min_ms = 0;

    // The frame rate and times (renderer::draw_stats) in the top-left corner, over the game's
    // drawing. Also --stats.
    bool show_stats = false;
};

struct FrameInfo
{
    u32 index; // Frames since the loop started.
    f32 dt;    // Seconds per tick: fixed (1/60; 1/50 with PAL in M3), not measured: overview.md §3.
};

class Game
{
public:
    Game() = default;
    virtual ~Game() = default;

    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;

    // Called once, before anything is initialized.
    virtual Config config() const { return {}; }

    // Called once the window and renderer are up. Returning false exits with code 1.
    virtual bool init() { return true; }

    virtual void update(const FrameInfo& frame) = 0;
    virtual void render(renderer::Renderer& renderer) = 0;

    // Called once after the last frame, before the renderer and window shut down.
    virtual void shutdown() {}

    // Input: a game with Pads or a Keyboard returns its sys::input::InputReplay, which run
    // then updates before every update() (the game no longer calls their update()) and records or
    // plays back with --record-input, --play-input and --synthetic-input. The default does
    // nothing: a game without input links none of it.
    virtual InputHook& input_hook();

    // Optional: a hash of the game's state after update(), stored in a recording and checked on
    // playback, which reports the first frame that differs. 0 is no hash.
    virtual u64 state_hash() const { return 0; }

    // Ends the loop after the current frame. A nonzero exit code is the process's, unless
    // something else failed first (a test sample's verdict).
    void request_quit(int exit_code = 0)
    {
        m_quit_requested = true;
        m_exit_code = exit_code;
    }
    bool quit_requested() const { return m_quit_requested; }
    int exit_code() const { return m_exit_code; }

    // The renderer, from init() through shutdown(): textures and palettes are created and destroyed
    // there, outside frames.
    renderer::Renderer& renderer() const
    {
        EMBER_ASSERT_MSG(m_renderer != nullptr, "the renderer is reachable from Game::init() on");
        return *m_renderer;
    }

    // The asset manager, from init() through shutdown(), when Config::assets.enabled.
    assets::AssetManager& assets() const
    {
        EMBER_ASSERT_MSG(m_assets != nullptr, "the asset manager needs game::Config::assets.enabled");
        return *m_assets;
    }

private:
    friend int run(Game& game, int argc, char** argv);

    renderer::Renderer* m_renderer = nullptr;
    assets::AssetManager* m_assets = nullptr;
    bool m_quit_requested = false;
    int m_exit_code = 0;
};

// Runs the game until it requests to quit, the window closes, or `--frames N` frames have run.
// Returns the process exit code.
int run(Game& game, int argc, char** argv);

} // namespace ember::game

// Defines main() for a game type. The game object is a function-local static, so it stays off
// the main thread's stack.
#define EMBER_IMPL_GAME_MAIN(GameType)                     \
    int main(int argc, char** argv)                        \
    {                                                      \
        static GameType ember_game;                        \
        return ::ember::game::run(ember_game, argc, argv); \
    }
