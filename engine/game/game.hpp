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

#include "ember/engine/renderer/renderer.hpp"
#include "ember/engine/types.hpp"

namespace ember::game
{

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

    // The log file under user/ (also --log-file): every log line, opened and closed per line.
    // Opt-in: about 23 ms a line on a console over USB. Null name: "ember.log".
    bool log_file = false;
    const char* log_file_name = nullptr;
    // TODO(M3): carry the frame buffer and depth buffer formats (gs::FrameFormat / DepthFormat)
    // and the display mode here, passed on to renderer::Config.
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

    // Ends the loop after the current frame.
    void request_quit() { m_quit_requested = true; }
    bool quit_requested() const { return m_quit_requested; }

private:
    bool m_quit_requested = false;
};

// Runs the game until it requests to quit, the window closes, or `--frames N` frames have run.
// Returns the process exit code.
int run(Game& game, int argc, char** argv);

// The value after `name` on run()'s command line ("--read-mib 1024"), or fallback when it is
// absent. Scanned from argv[0]: PCSX2's -gameargs passes the arguments with no program name first.
u32 command_line_u32(const char* name, u32 fallback);

namespace detail
{
// The value of `--frames N` in the command line, or 0 (no limit). Scans from argv[0]: PCSX2's
// -gameargs passes the arguments with no program name first.
u32 parse_max_frames(int argc, const char* const* argv);

// Whether the flag appears in the command line, scanned from argv[0] as above.
bool has_flag(int argc, const char* const* argv, const char* flag);

// The argument after the last `flag` ("--data-probe x.bin" gives "x.bin"), or null when the flag
// is absent or last. Scanned from argv[0] as above.
const char* flag_value(int argc, const char* const* argv, const char* flag);
} // namespace detail

} // namespace ember::game

// Defines main() for a game type. The game object is a function-local static, so it stays off
// the main thread's stack.
#define EMBER_IMPL_GAME_MAIN(GameType)                     \
    int main(int argc, char** argv)                        \
    {                                                      \
        static GameType ember_game;                        \
        return ::ember::game::run(ember_game, argc, argv); \
    }
