# Ember Engine: guide for coding agents and contributors

Ember is a PlayStation 2 game engine in modern C++ (gnu++20, no exceptions, no RTTI, single
precision only). The PC build (macOS/Windows/Linux, Vulkan, glfw, miniaudio) is the development
host and test platform. Tools are Rust. Read these before working:

- [docs/design.md](docs/design.md): the vision and conventions.
- [docs/architecture/overview.md](docs/architecture/overview.md): the architecture, with links to
  each discipline's document.
- [docs/roadmap.md](docs/roadmap.md): the milestones; tick checklist items as they land.
- [docs/decisions.md](docs/decisions.md): decisions already taken. Don't re-litigate them; add a
  new entry if one must change.
- `.claude/rules/*.md`: hard-won hardware, toolchain and process rules. They load automatically
  for matching paths. Read the relevant one before touching that area.

## Environment

| Need | Notes |
|---|---|
| ps2dev toolchain | `PS2DEV` exported (e.g. in `~/.zshenv`); `PS2SDK` defaults to `$PS2DEV/ps2sdk`. Provides `mips64r5900el-ps2-elf-*` (GCC 15) and `dvp-as`. |
| CMake ≥ 3.25, Ninja, Clang | PC builds use Clang; PS2 builds use `cmake/toolchains/ps2-ee.cmake`. |
| Rust (latest stable) | `tools/` workspace; the build also runs cargo for oxide-vusl (`external/oxide-vcl`), ember-tex (the boot splash, D-56, D-64; ember-cook links it to cook textures, materials and displacement maps) and ember-font (the debug font, D-62). |
| Vulkan (PC) | No SDK link: volk finds the loader at runtime (macOS: `brew install vulkan-loader molten-vk`). `glslc` compiles the PC shaders (`brew install shaderc`, or the Vulkan SDK). Optional validation (on by default in Debug builds, `--gpu-validation on|off` in any): `brew install vulkan-validationlayers`, and on macOS run with `DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib` (the VS Code PC launch sets it; the GPU unit tests need it too) because Homebrew's layer manifest names its library without a path. |
| PCSX2 | `[EmuCore] HostFs`, `[Logging] EnableIOPConsole` and `EnableFileLogging` must be `true` in the user's PCSX2.ini. Never change the user's emulator settings: ask. |
| Drive images (optional) | `scripts/make_iso.py` needs only Python 3; `scripts/make_usb_image.py` needs macOS's `hdiutil`; `scripts/make_hdd_image.py` needs `pfsshell` (built from github.com/ps2homebrew/pfsshell with meson, installed in `$PS2DEV/bin`); `scripts/make_memcard.py` (blank scratch memory cards) needs only Python 3. See `.claude/rules/testing.md`. |
| Submodules | `git submodule update --init --recursive` (all pinned in `external/`). |

The checkout directory must be named `ember`: headers are included as `"ember/engine/..."` with
the parent directory as the include root (decision D-7).

## Build, run, test

```sh
cmake --workflow --preset ps2-debug          # configure + build: engine, tests, samples (PS2)
cmake --workflow --preset pc-debug           # same for PC
cmake --workflow --preset pc-asan            # PC + ASan/UBSan at -O1, and runs the unit tests
cmake --workflow --preset pc-coverage        # PC unit tests with coverage: core lines >= 90%
cargo build --manifest-path tools/Cargo.toml # ember-run, ember-lint, ember-cook
cargo run --manifest-path tools/Cargo.toml -p ember-cook -- codegen  # regenerate engine/assets/formats/generated/ (D-67)

tools/target/debug/ember-run run  build/ps2-debug/bin/hello-triangle.elf       # PCSX2 (Ctrl+C stops)
tools/target/debug/ember-run run  build/ps2-debug/bin/hello-triangle.elf -- --frames 300  # stops at exit
tools/target/debug/ember-run run  build/pc-debug/bin/hello-triangle -- --frames 120
tools/target/debug/ember-run test build/ps2-debug/bin/ember-unit-tests.elf    # PCSX2, stops at summary
tools/target/debug/ember-run test build/pc-asan/bin/ember-unit-tests [-- Filter]
tools/target/debug/ember-run test build/ps2-debug/bin/ember-unit-tests.elf -- --filter Suite.  # PCSX2, filtered
tools/target/debug/ember-run run  build/ember-disc.iso -- --frames 300          # boots a disc image (scripts/make_iso.py)
tools/target/debug/ember-run run  build/ps2-debug/bin/save-test.elf -- --expect-cards 1 --format  # scratch cards only (testing.md)
tools/target/debug/ember-run run  build/ps2-debug/bin/input-test.elf            # pads and keyboard: logs presses, colours the screen
tools/target/debug/ember-run run  build/ps2-debug/bin/crash-test.elf -- --crash trap  # a crash report, symbolized (testing.md)
tools/target/debug/ember-run run  build/pc-debug/bin/replay-test -- --synthetic-input 7 --record-input user/replay.einp --frames 600  # then --play-input user/replay.einp
tools/target/debug/ember-run run  build/ps2-profile/bin/hello-triangle.elf -- --frame-log user/frames.eflg --frames 600
tools/target/debug/ember-prof summary build/ps2-profile/runs/<run>/frames.eflg  # or csv: binary frame log rows
tools/target/debug/ember-run run  build/ps2-debug/bin/display-test.elf -- --cycle 60 --verify  # every display mode, captured and checked
tools/target/debug/ember-run run  build/ps2-debug/bin/texture-test.elf -- --verify   # textures, palettes, sprites, the texture cache
tools/target/debug/ember-run run  build/ps2-debug/bin/font-test.elf -- --interlace frame  # the debug font in a mode, for eyes
tools/target/debug/ember-run run  build/ps2-debug/bin/lit-cube.elf -- --verify      # 3D: a lit, textured, two-pass cube, probed
tools/target/debug/ember-run run  build/ps2-debug/bin/material-test.elf -- --verify # the cooked materials, checked pixel for pixel
tools/target/debug/ember-run run  build/ps2-debug/bin/bump-cube.elf -- --smoketest  # the gate scene against its PS2 references
tools/target/debug/ember-run run  build/pc-debug/bin/bump-cube --bless samples/bump-cube/references/pc  # new references (explain why)
tools/target/debug/ember-run run  build/ps2-debug/bin/displace-cube.elf -- --smoketest  # VU1 Displace: displaced faces, 5 frames
tools/target/debug/ember-run run  build/ps2-debug/bin/asset-test.elf -- --verify   # a cooked package mounted, gathered, inflated, checked
tools/target/debug/ember-run run  build/ps2-debug/bin/hires-cube.elf -- --mode 720p  # 480i/480p/720p/1080i live (L1/R1); --smoketest
tools/target/debug/ember-run run  build/ps2-debug/bin/hello-triangle.elf -- --video 1080i  # any game in HD: 16/16 without depth (D-72)
build/pc-debug/tools/ember/release/ember-cook list build/pc-debug/bin/packages/asset-test/asset-test.epk  # a package's TOC
tools/target/debug/ember-run run  build/pc-debug/bin/hello-triangle -- --stats  # any game: fps and frame times at the top left
tools/target/debug/ember-run run  build/ps2-profile/bin/hello-triangle.elf -- --serial-frames --frame-log user/serial.eflg --frames 600  # PS2 frames serial, not pipelined
tools/target/debug/ember-run run  build/ps2-debug/bin/hello-triangle.elf -- --frames 130 --capture 120 --capture-splash  # user/captures/capture-*.png
tools/target/debug/ember-run run  build/pc-debug/bin/hello-triangle -- --pc-resolution window  # PC: draw at the window's pixels (or 1920x1080; default console)
tools/target/debug/ember-lint                                                 # banned APIs in engine/, samples/
```

- Presets: `ps2-{debug,profile,profile-lto,release,release-lto}` and
  `pc-{debug,asan,coverage,profile,profile-lto,release,release-lto}`. Output goes to
  `build/<preset>/bin/`; PCSX2 run artefacts go to `build/<preset>/runs/<name>-<time>/`.
- VS Code: Shift+Cmd+B builds everything (tools, PS2 debug, PC debug). F5 runs the chosen sample in
  PCSX2, or under lldb on PC.
- Debug is `-O2` on PS2 (`-O0` on PC) with asserts. Profile is `-O3` with profiler/log and **no
  asserts**. Release is `-O3` with nothing.

## Definition of done for a change

1. It builds warning-free (`-Werror`) for **both** `ps2-debug` and `pc-debug`. Engine code must
   compile for the EE even when you only tested on PC.
2. Unit tests pass in `pc-asan` and, for anything touching PS2 code, in PCSX2 via
   `ember-run test`. New behaviour comes with `EMBER_TEST`s in `engine/tests/unit/`, mirroring the
   module path.
3. `ember-lint` is clean. For tools, `cargo fmt --check` and
   `cargo clippy --all-targets -- -D warnings` are clean.
4. Docs follow the code: architecture docs when an interface changes, a `decisions.md` entry for a
   new decision, roadmap checkboxes.
5. Claims match evidence. A PCSX2 pass is not a hardware pass; say which you ran (see
   `.claude/rules/testing.md`).

## Conventions (summary; details in `.claude/rules/cpp-style.md`)

- **File header:** every source file (C++, VUSL, GLSL, CMake, Rust, linker script) opens with the
  standard banner: a `====` rule, `Ember Engine: A PlayStation 2 Game Engine`, `License:`,
  `File:` (the file name), `Brief:`, any longer notes, and a closing rule. Ember's own code is `License: MIT OR Apache-2.0`; a file derived
  from third-party code keeps that code's license and notice (e.g. `engine/ps2/linkfile.ld`).
- **Formatting:** C++ follows the root `.clang-format` (`clang-format -i`); Rust follows rustfmt.
- **File extensions:** C++ headers are `.hpp`, C++ sources `.cpp`. `.h` is reserved for
  headers C code includes too (EE↔IOP protocol headers) and for third-party/SDK headers.
- **Naming:** `snake_case` functions, variables and namespaces; `PascalCase` types and scoped
  enum values; `kConstants`; `m_` private members; `UPPER_CASE` macros. `Type* var`.
- **Namespaces:** one engine namespace `ember`, with module sub-namespaces matching folders
  (`ember::gfx::dma` ↔ `engine/ps2/gfx/dma/`).
- **Macros:** `EMBER_*` configuration macros are always 0/1. Use `#if`, never `#ifdef`.
- **Types:** `ember::u32` etc. are the SDK's own types. No `<cstdint>` types, no `double`, no
  `<cmath>`, no allocating std containers.
- **Asserts:** `EMBER_VERIFY` for load/init validation (every build); `EMBER_ASSERT` for per-frame
  checks (Debug only).
- **Containers and ownership:** new code uses Ember's containers (`Array`, `HashMap`, ...) and
  `mem::UniquePtr` (`UniquePtr<T[]>` for buffers) instead of raw pointers and counts wherever
  that costs nothing at run time; range-for unless the index is needed.
- **Memory:** allocate with `mem::alloc/create/make_unique` and a `mem::Tag`
  (`engine/mem/mem.hpp`); no raw `new`/`malloc` (ember-lint), nothing tagged before
  `mem::enter_main()` (globals use `mem::DeferredObject`).
- **Platform code:** `engine/ps2/` and `engine/pc/`, reached through dispatch headers
  (`engine/gfx.hpp`, ...). Same class and member names on both platforms; no virtuals or concepts
  for parity.
- **Games and samples** implement `ember::game::Game` and end with `EMBER_IMPL_GAME_MAIN(Type)`
  (`engine/game/game.hpp`): no `main()`, no platform code. They draw through `ember::renderer`.
- **Tests:** `EMBER_TEST(Suite, Name)` with `EMBER_CHECK`, `EMBER_CHECK_EQ`, `EMBER_CHECK_NEAR`,
  `EMBER_REQUIRE`.

## Working with PCSX2 and hardware

- One emulator at a time. Never kill, signal or reuse a PCSX2 session you did not start
  (`ember-run` refuses to start while one is running). Stop your own with SIGINT.
- The agent cannot see the PCSX2 window. Rely on the engine's log, and later on VRAM captures
  (milestone M3). Ask the user to look when only eyes can verify.
- Hardware is the judge for timing, DMA coherency, VU memory, display modes and standalone boot.
  PCSX2 is a regression gate.

## Repository layout

```
cmake/          toolchains, EmberOptions/Warnings/Vu/Irx/Game/Tests helpers
engine/         ember::engine: core at top level, ps2/ and pc/ platform code, tests/
samples/        games built through ember_add_game_executable (hello-triangle, ...)
assets/         engine source assets with their licenses (fonts/: the debug font's BDF and OFL.TXT)
tools/          Rust workspace: ember-run, ember-lint, ember-prof, ember-tex, ember-font, ember-formats, ember-cook (more per docs/architecture/tools.md)
scripts/        PCSX2 test images: make_iso.py (disc), make_usb_image.py (FAT32), make_hdd_image.py (APA/PFS), make_memcard.py (blank card)
external/       pinned submodules (oxide-vcl, glfw, imgui, miniaudio, miniz, volk, Vulkan-Headers, VMA, pl_mpeg)
docs/           design, architecture, roadmap, decisions, reuse
```

## Commits

Before every commit:

1. **Format** every added or modified C/C++ file with clang-format (never files in `external/`):

   ```sh
   { git diff --name-only --diff-filter=d HEAD; git ls-files --others --exclude-standard; } \
       | grep -E '\.(h|hpp|c|cpp)$' | grep -v '^external/' | xargs -r clang-format -i
   ```

   Then rebuild: formatting can re-wrap a line, which must still pass the definition of done.
2. **Regenerate the compile commands database** when the change adds, removes or renames source
   files: `cmake --preset ps2-debug && cmake --preset pc-debug`. IntelliSense reads
   `build/<preset>/compile_commands.json` (`.vscode/c_cpp_properties.json`), which is not
   committed. `cmake --workflow` also refreshes it.

Use a short imperative subject with an area prefix, e.g. `Build: add the IOP toolchain` or
`Renderer: pipeline the display list`, followed by a body that explains why. Don't commit `build/`
or `tools/target/`. Ported code needs a provenance entry in `docs/reuse.md`.
