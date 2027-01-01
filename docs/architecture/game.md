# Game Framework (`ember::game`)

A game (or an Ember sample) is one class and one macro. The engine owns `main()`, the platform
setup, the frame loop and frame pacing, so game code contains no platform code and builds
unchanged for PS2 and PC. [samples/hello-triangle](../../samples/hello-triangle/main.cpp) is
the reference.

```cpp
#include "ember/engine/game/game.hpp"

class HelloTriangle final : public ember::game::Game
{
public:
    ember::game::Config config() const override;                 // title, size (defaults: "Ember", 640x448)
    bool init() override;                                        // optional; false exits with code 1;
                                                                 // renderer() is reachable from here (textures)
    void update(const ember::game::FrameInfo& frame) override;   // frame.index, frame.dt
    void render(ember::renderer::Renderer& renderer) override;   // clear colour, canvas triangles
    void shutdown() override;                                    // optional
};

EMBER_IMPL_GAME_MAIN(HelloTriangle)
```

```cmake
ember_add_game_executable(hello-triangle SOURCES main.cpp)
```

## 1. The loop

`EMBER_IMPL_GAME_MAIN(Type)` defines `main()`, which keeps the game object in a function-local
static (off the 256 KiB main stack) and calls `ember::game::run(game, argc, argv)`:

```
crash handlers ─▶ config() ─▶ [log file] ─▶ sys::Window::init ─▶ renderer::Renderer::init (splash) ─▶ sys::boot ─▶ fs::init ─▶ Game::init ─▶ hold_splash
    loop:  window.poll_events ─▶ input.begin_frame ─▶ Game::update ─▶ input.end_frame(state_hash)
           ─▶ begin_frame ─▶ Game::render ─▶ end_frame ─▶ frame log row ─▶ sys::update_appenders
           until request_quit(), the window closes (PC: close button or Esc) or --frames N
      (after Game::init: sys::release_boot_data, then --frame-log starts)
frame log stop ─▶ Game::shutdown ─▶ Renderer::shutdown ─▶ Window::shutdown ─▶ fs::shutdown (log file: Direct)
```

- **Pacing.** `end_frame()` waits for vsync on PS2 and presents through a FIFO swapchain on PC,
  so both run at the display rate. `FrameInfo::dt` is the fixed tick, 1/60 s (1/50 s once PAL
  arrives in M3), never a measured frame time: gameplay runs on a fixed tick
  ([overview.md §3](overview.md#3-frame-timeline)).
- **Profiling.** Each frame is a `profile::FrameProfiler` frame with three scopes: `update`
  (input poll and `Game::update`), `render` and `present` (`end_frame()`, which holds the PS2's
  vsync wait). In profiler builds (Debug, Profile) the loop logs a report after `Ran N frames`:
  the mean and maximum frame time and the slowest frame's scopes ([core.md §7](core.md#7-time-and-profiling)).
  `--frame-log user/frames.eflg` also writes every frame's scopes and counters as a binary row
  (core.md §7.3), and `sys::update_appenders()` starts the flushes its interval made due.
- **Hooks are virtual** (one call per hook per frame), as `world::System` is (D-19, D-26).
- **`--frames N`** ends the run after N frames (smoketests, CI); 0 or absent runs until quit.
  The scan starts at `argv[0]`: PCSX2's `-gameargs "--frames N"` passes the arguments with no
  program name first.
- **Display and splash** (rendering.md §1.1, D-56). `Config::display` picks the output, standard,
  interlace and frame and depth formats (by default auto-standard interlaced FIELD, 32/32 with a
  16-bit depth buffer); `--video auto|ntsc|pal|480p|720p|1080i` (480p runs in FRAME mode; 720p
  and 1080i also pick 16/16 without depth, the one layout that fits them, D-72),
  `--interlace field|frame`, `--frame-format 32|32-16|16` and `--depth 16|32|none` override it. On
  PC, `display.pc_resolution` sets the drawing size (D-57: the PS2 canvas by default, the window's
  pixels, or a fixed size; `--pc-resolution console|window|<W>x<H>`), and `Config::gpu_validation`
  (or `--gpu-validation on|off`) switches Vulkan validation, on by default in Debug builds. The
  window and renderer start before the IOP boots, so the splash (`Config::splash`, nullptr for
  Ember's logo) shows through the boot and `Game::init`; `Config::splash_min_ms` or
  `--splash-ms N` keeps it up at least that long, counted from when it appeared.
  `Config::pipelined_frames` (default true; `--serial-frames` turns it off) lets the PS2 build the
  next frame while the GS draws this one (D-58). A game changes
  modes between frames with `Renderer::set_display`.
- **Captures.** `--capture 60,120` writes frames 60 and 120 to `user/captures/capture-60.png` and
  `user/captures/capture-120.png` (PS2: read back from VRAM; PC: the render target, at the drawing
  size whatever the window's); `--capture-splash` writes the splash to
  `user/captures/capture-splash.png`. The folder is made on the first capture
  (`renderer::write_capture`).
- **Stats overlay.** `--stats` (or `Config::show_stats`) draws the frame rate and times
  (`Renderer::stats()`, `renderer::draw_stats`) in the debug font at the top left, after
  `Game::render`, in every build.
- **Exit code.** `request_quit(code)` sets it when nothing else failed first (a test sample's
  verdict, `samples/display-test`).
- **Boot.** `config()` is read first. `sys::boot(argc, argv)` then boots the IOP on the PS2 for
  the profile the launch path gives, and `--boot-profile host|usb|hdd|disc` overrides it
  (system.md §2). After `Game::init` returns, `sys::release_boot_data()` hands the embedded IOP
  modules' memory to the heap.
- **Files.** `fs::init` mounts `data/` and `user/` (system.md §3.2) from `Config::data_probe` (a
  path under `data/` that marks the data root; null: the executable's folder) and
  `Config::user_folder` (PC's per-user folder; null: the title). `Config::log_file` or
  `--log-file` writes the log to `user/<log_file_name>` (`ember.log` by default), from the boot's
  first line; a disc boot mounts no `user/`, so the log stays on stdout. `--data-probe <path>`
  replaces `Config::data_probe` for one run (a test image's marker,
  `scripts/make_{iso,usb_image,hdd_image}.py`). `fs::shutdown` runs before the ledger check; the
  log file keeps its own path, so it still gets `Goodbye`.
- **Memory cards.** `Config::memory_cards` starts the card drivers right after `fs::init` and
  mounts `mc0/` and `mc1/` (system.md §3.5); a game saves through `sys::save::SaveStorage`
  (§4). Before `Goodbye`, `run` waits until no card has been written for 6.5 s, since PCSX2 holds
  a written card busy for 300 vsyncs and asks before shutting down.
- **Assets** (streaming.md §2, D-68). `Config::assets.enabled` starts an `assets::AssetManager`
  after `fs::init`, reached through `Game::assets()` from `init()` through `shutdown()`: the game
  mounts packages (`data/packages/<target>/<name>.epk`, cooked by `ember_add_package`) and
  requests assets by id. `run` updates it every frame before `Game::update` and shuts it down after
  `Game::shutdown`, before the renderer. `--smoketest` runs load in `Mode::BlockingAtFence`.
  `Config::async_reader` (on whenever assets are) starts the engine's background loader,
  `sys::fs::async_reader()` (system.md §3.3), sized by `max_requests` and `max_files`.
- **Crash reports.** `run` calls `debug::install_crash_handlers()` first (PS2, D-51): CPU
  exceptions, fatal errors and failed asserts then log the registers and call stack and show on
  the debug screen (core.md §2). `samples/crash-test` exercises them.
- **Input** (`sys::input`, system.md §5, D-53). A game creates `Pads` and a `Keyboard` if it wants
  them, and returns an `InputReplay` built over them from `input_hook()`:

  ```cpp
  sys::input::Pads m_pads;  sys::input::Keyboard m_keyboard;
  sys::input::InputReplay m_replay{ &m_pads, &m_keyboard };
  game::InputHook& input_hook() override { return m_replay; }
  u64 state_hash() const override { ... }                     // optional
  ```

  - **Every frame:** before `Game::update`, `run` has the hook update the devices (the game no
    longer calls their `update()`), record them, or play a recording back into them.
  - **After update:** the frame's `state_hash()` is recorded, or checked against the recording.
  - **Flags:** `--record-input user/x.einp`, `--play-input …` and `--synthetic-input SEED`.
  - **End of a playback:** the run ends with the recording, with exit code 1 when a hash differed.
  - **Without input:** the default hook is a blank `game::InputHook`, so a game with no input
    loads and links none of it (`nm`: hello-triangle has no `padInit` and no `InputReplay`).
- **Command line.** `run` saves `argc`/`argv` with `sys::cmdline::init` first thing; the flags
  above and a game's own (`sys::cmdline::flag_u32("--name", fallback)`) are read from there
  (system.md §2.3).
- The log keeps the lines tools rely on: the start-up banner, `Ran N frames` and
  `Goodbye (exit code N)`.

## 2. Platform pieces

| Piece | PS2 | PC |
|---|---|---|
| `sys::Window` (`engine/sys/window.hpp`) | No-op: the GS is the display; never asks to close | glfw window, no client API; Esc or close requests quit |
| `renderer::Backend` (`engine/renderer/backend.hpp`) | `gfx::gs::Device`, Ember's GIF/VIF/DMA encoders + a VU1 program | Vulkan ([rendering.md §2.5](rendering.md#25-minimal-renderer-pre-m3)) |

Both are one declaration with a definition per platform (D-31).

## 3. What comes later

- `FrameInfo::dt` at 1/50 s in PAL modes.
- The PC window's Esc still quits.
- The IOP boot (`sys::iop::ModuleManager`, M2) runs before `Game::init`.
- `world::World` and its systems (M6) are driven from `update()`.
