# Build System and Repository Layout

See [overview.md](overview.md) for how this fits the rest of the engine.

## 1. Repository layout

```
ember/
├── CMakeLists.txt  CMakePresets.json  LICENSE-MIT  LICENSE-APACHE  README.md  AGENTS.md  CLAUDE.md(→AGENTS.md)
├── .claude/rules/{cpp-style,ps2-platform,gs-renderer,vu-microprograms,memory,iop,testing,rust-tools}.md
├── .claude/skills/{build,test,run,vu-program,new-module}/SKILL.md   # + capture (M3), cook (M4)
├── .github/workflows/{engine.yml,tools.yml}
├── cmake/
│   ├── toolchains/ps2-ee.cmake (+ ps2-iop.cmake in M7)  # modern; no CMakeForceCompiler
│   ├── EmberOptions.cmake    # configurations → EMBER_* 0/1 defines
│   ├── EmberWarnings.cmake   # strict -Werror set for engine code, relaxed for external/
│   ├── EmberVu.cmake         # ember_add_vu_programs(): oxide-vusl → .vsm/.vusl.hpp → dvp-as
│   ├── EmberShaders.cmake    # ember_add_shaders(): glslc → SPIR-V word lists (PC only)
│   ├── EmberSplash.cmake     # ember_add_splash_image(): PNG → baked boot splash source (D-56)
│   ├── EmberIrx.cmake        # ember_embed_irx(): .incbin into .bootdata
│   ├── EmberGame.cmake       # ember_add_game_executable(), ember_cook_assets()
│   └── EmberTests.cmake      # ember_add_test_executable() (whole-archive registration)
├── assets/                   # source assets shipped with the engine (glTF/PNG/WAV)
├── build/                    # untracked: <preset>/, cache/, cooked/, test-results/
├── docs/                     # design.md, architecture/*.md, roadmap.md, decisions.md, reuse.md, plans/, images/
├── external/                 # submodules: imgui, glfw, miniaudio, miniz, volk, Vulkan-Headers,
│                             #   VulkanMemoryAllocator, pl_mpeg, oxide-vcl
├── samples/third-person-game/
├── tools/                    # Cargo workspace (tools.md) + scripts/
└── engine/
    ├── config.hpp types.hpp assert.hpp log.hpp hash.hpp string.hpp  # core, all platforms
    ├── containers/ mem/ math/ json/ time/ profile/ test/
    ├── sys.hpp gfx.hpp renderer.hpp audio.hpp video.hpp net.hpp   # platform dispatch headers
    ├── sys/ (fs/, save/, input/ shared code)  renderer/  assets/  audio/  video/
    ├── world/  physics/  debug/  net/
    ├── ps2/
    │   ├── sys.hpp sys/{thread,iop,fs,save,input,crash}/   # sys/iop = EE-side module manager
    │   ├── gfx.hpp gfx/{gs,dma,vif,vu,vram,hires}/  gfx/vu1progs/*.vusl *.vush
    │   ├── math/ (VU0 macro-mode specializations)
    │   ├── renderer/ audio/ video/ net/
    │   ├── iop_modules/ember_audio/   # custom IRX sources (C, IOP toolchain)
    │   └── linkfile.ld  boot.cpp      # _ps2sdk_memory_init hook, main entry
    ├── pc/
    │   ├── sys.hpp sys/  gfx.hpp gfx/vk/  renderer/vk/{backend.cpp, shaders/}  audio/ video/ net/
    │   └── macos/ windows/ linux/
    └── tests/{unit/, smoke/, data/}
```

Each module lives in a folder named after its namespace, without the platform part. For
example, `ember::gfx::dma` lives in `engine/ps2/gfx/dma/` and `ember::sys::fs` in
`engine/sys/fs/` (shared) plus `engine/ps2/sys/fs/` and `engine/pc/sys/fs/` (platform).
`engine/ps2/sys/iop/` is the EE-side module manager. `engine/ps2/iop_modules/` holds the
sources of the IRX modules that run on the IOP itself. Code specific to a PC rendering API lives
only in `engine/pc/gfx/<api>/` and `engine/pc/renderer/<api>/` (Vulkan: `vk/`), selected by
`EMBER_PC_RENDERER_<API>` (D-45).

`samples/` is a top-level directory added to the layout in [design.md](../design.md); it holds
game code built on Ember (decision D-6).

## 2. Toolchains and presets

Every target builds with CMake. ps2sdk ships `samples/ps2dev.cmake` (EE) and
`samples/ps2dev_iop.cmake` (IOP), which show the toolchain works under CMake. They use the
deprecated `CMakeForceCompiler`, add no libraries, and have no rules for VU code or IRX
embedding, so Ember writes its own:

- `cmake/toolchains/ps2-ee.cmake`: `mips64r5900el-ps2-elf-gcc/g++`, requires the `PS2SDK` and
  `PS2DEV` environment variables, sets `-D_EE -G0`, the link script, and
  `-Wl,-zmax-page-size=128`.
- `cmake/toolchains/ps2-iop.cmake` (arrives with the first IRX, milestone M7):
  `mipsel-none-elf-gcc` for IRX modules, with helpers for IOP
  imports and exports.

If CMake hits a blocker in milestone M0, the fallback is plain Makefiles for the PS2 target
only (decision D-2).

### 2.1 Presets (`CMakePresets.json`)

| Preset | Toolchain | Optimization | Features (`EMBER_*` = 1) |
|---|---|---|---|
| `ps2-debug` | ee-gcc | `-O2 -g` | DEBUG, ASSERTS, LOG, PROFILER, IMGUI, MEM_TRACKING, DEBUG_LINK, EXCEPTION_HANDLER, CALLSTACK, DEBUG_SCREEN, GPU_DUMP |
| `ps2-profile` / `ps2-profile-lto` | ee-gcc | `-O3` (+`-flto`) | PROFILE, LOG, PROFILER, IMGUI (optional), DEBUG_LINK, EXCEPTION_HANDLER, CALLSTACK, DEBUG_SCREEN, GPU_DUMP |
| `ps2-release` / `ps2-release-lto` | ee-gcc | `-O3` (+`-flto`) | RELEASE only |
| `pc-debug` | clang | `-O0 -g` | same as ps2-debug, less the four PS2-only debug features |
| `pc-asan` | clang | `-O1 -g -fno-omit-frame-pointer` + ASan/UBSan | same as ps2-debug |
| `pc-coverage` | clang | `-O0 -g` + source-based coverage | same as ps2-debug; builds the `coverage` target |
| `pc-profile` / `pc-profile-lto` | clang | `-O3` (+`-flto`) | same as ps2-profile, less the four PS2-only debug features |
| `pc-release` / `pc-release-lto` | clang | `-O3` (+`-flto`) | RELEASE only |
| `iop` (sub-build) | iop-gcc | `-Os` | builds `ember_audio.irx` |

Notes:
- PS2 Debug stays at `-O2`, because `-O0` on the EE is too slow to be useful.
- Profile has **no asserts**, so its performance stays close to Release. It keeps logging, the
  profiler and the debug link.
- ASan/UBSan builds use `-O1`, so they run fast enough for smoketests.
- The PS2 debug features (D-51, D-52; core.md §2): `EXCEPTION_HANDLER` (libeedebug's level 1
  vectors), `CALLSTACK` (the unwinder), `DEBUG_SCREEN` (the 8x8 text screen) and `GPU_DUMP` (the
  graphics path dumps and the renderer's wait deadlines). Each has a CMake cache variable,
  `EMBER_EXCEPTION_HANDLER`, `EMBER_CALLSTACK`, `EMBER_DEBUG_SCREEN` and `EMBER_GPU_DUMP`: empty (the
  default) is ON except in Release, `ON`/`OFF` overrides it. An application overrides one for the
  whole build (`-DEMBER_DEBUG_SCREEN=OFF`, or `set(EMBER_DEBUG_SCREEN OFF CACHE STRING "")` before
  adding Ember), since the engine library is shared by every executable of a build. A feature that
  is off is not compiled, and its libraries are not linked. On PC all four are 0 and `ON` is a
  configure error.
- `pc-coverage` (`EMBER_COVERAGE`) instruments with `-fprofile-instr-generate -fcoverage-mapping`
  and skips dead stripping. Its workflow builds the `coverage` target: the unit tests run, and
  `cmake/EmberCoverage.cmake` reports core's line coverage and fails below
  `EMBER_COVERAGE_THRESHOLD` (90, the M1 gate). See debug-and-testing.md §5.1.
- doom3-bfg-ps2 measured `-O3` adding 0.7 MB of code for no gain over `-O2`. Ember uses `-O3`
  as specified and re-measures at milestone M5; cold code may move to `-Os` per file
  (decision D-9).

### 2.2 Compiler flags

All C++ code:
```
-std=gnu++20 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-strict-aliasing
-fno-math-errno -fno-trapping-math -fno-signed-zeros
-ffunction-sections -fdata-sections            (+ -Wl,--gc-sections)
```

`-fno-signed-zeros` lets GCC emit `min.s`/`max.s` on the EE. `-fno-strict-aliasing` can cause
spills; fix those with `__restrict` locals at the point of use.

Warnings for engine code use the same set as doom3-bfg-ps2. `external/` and SDK headers are
included with `-isystem`, so these warnings do not apply to them:
```make
-Wall -Wextra -Werror \
-Wshadow -Wdouble-promotion -Wconversion -Wsign-conversion \
-Wformat=2 -Wno-format-nonliteral -Wundef -Wpointer-arith \
-Wcast-align -Wwrite-strings -Wredundant-decls -Wnull-dereference \
-Wnon-virtual-dtor -Woverloaded-virtual -Wvla \
-Wlogical-op -Wduplicated-cond -Wduplicated-branches      # GCC-only; omitted on Clang
```

### 2.3 Configuration macros (`engine/config.hpp`)

All configuration macros are defined to 0 or 1, never left undefined. Code tests them with
`#if`, never `#ifdef`. `-Wundef` turns a misspelled macro into a compile error.

```cpp
// Set by EmberOptions.cmake. Never #ifdef these.
// EMBER_PLATFORM_PS2  EMBER_PLATFORM_PC  EMBER_PLATFORM_WINDOWS  EMBER_PLATFORM_MACOS  EMBER_PLATFORM_LINUX
// EMBER_PC_RENDERER_VK  (one PC rendering API is 1 on PC, all are 0 on PS2; D-45)
// EMBER_BUILD_DEBUG   EMBER_BUILD_PROFILE  EMBER_BUILD_RELEASE   EMBER_BUILD_LTO
// EMBER_ENABLE_ASSERTS  EMBER_ENABLE_LOG  EMBER_ENABLE_PROFILER  EMBER_ENABLE_IMGUI
// EMBER_ENABLE_MEM_TRACKING  EMBER_ENABLE_DEBUG_LINK  EMBER_ENABLE_TESTS
// EMBER_ENABLE_EXCEPTION_HANDLER  EMBER_ENABLE_CALLSTACK  EMBER_ENABLE_DEBUG_SCREEN
// EMBER_ENABLE_GPU_DUMP  (PS2 only, D-51, D-52)
static_assert(EMBER_PLATFORM_PS2 + EMBER_PLATFORM_PC == 1);
static_assert(EMBER_PC_RENDERER_VK == EMBER_PLATFORM_PC);
static_assert(EMBER_BUILD_DEBUG + EMBER_BUILD_PROFILE + EMBER_BUILD_RELEASE == 1);
```

## 3. Custom build steps

**VU1 programs.** VU1 programs are written in VUSL and compiled by oxide-vusl (oxide-vcl's
GLSL-like front end). Each program produces three outputs: a `.vsm`, a C++ header describing
its VU memory layout, and an object file from `dvp-as`. The generated header is the contract
between EE and VU code: EE-side structs `static_assert` against it.

```cmake
ember_add_vu_programs(TARGET ember_engine
                      SOURCES engine/ps2/gfx/vu1progs/static.vusl ...)
# per file:
#   oxide-vusl --warnings-as-errors --header=<bin>/vu/static.vusl.hpp -o<bin>/vu/static.vsm static.vusl
#   dvp-as <bin>/vu/static.vsm -o <bin>/vu/static.o
```
- EE objects have an order-only dependency on the generated headers.
- oxide-vcl is a submodule in `external/oxide-vcl`, built once with
  `cargo build --release --locked`.
- A failed VU build must fail the whole build: stale `.vsm`/`.o` files from an earlier build
  must never get linked.

**IRX embedding.** Every game and test executable embeds the storage set
`EMBER_BOOT_IRX_MODULES` (`iomanX fileXio bdm bdmfs_fatfs usbd usbmass_bd ps2dev9 ps2atad ps2hdd
ps2fs`, about 190 KB, D-46) plus its own `IRX_MODULES`, through one `ember_embed_irx` call, which
generates an assembly file that `.incbin`s each module into the `.bootdata` section, after a
64-byte `.bootdata.header` that is spare for the heap's held-block header. The linker script puts
`.bootdata` at the first page past `_end` in its own segment (D-35); the heap holds it as its
first block, and after boot `mem::release_boot_data()` (called by the module manager) hands
that memory back. `EMBER_DECLARE_IRX` (`engine/ps2/sys/iop/irx.hpp`) declares the symbols weak,
so a module an executable leaves out has an empty image. `ember_add_test_executable` takes
`IRX_MODULES` too: the unit tests add `libsd.irx`, which they never start, to check that releasing
the boot data ends embedded starts. Modules
started later (e.g. the USB keyboard) are loose files that the EE reads into memory before
starting; LOADFILE must never read an IRX straight from `mass:`.

**Main thread stack size.** The cache variable `EMBER_MAIN_STACK_SIZE` (default 256 KiB) becomes
`-Wl,--defsym=_stack_size=...`. Builds with memory tracking paint the stack and check its high
water mark every frame.

**Heap arena.** The cache variable `EMBER_MEM_ARENA_MB` (default 32 on PS2, 128 on PC; 32 to 255)
becomes the `EMBER_MEM_ARENA_MB` define that caps the general heap's arena (D-36). The pc-asan
preset (`EMBER_SANITIZE`) also defines `EMBER_ENABLE_ASAN=1`, which routes `mem::alloc` to the
system allocator (D-33).

**PC shaders.** Vulkan builds (`EMBER_PC_RENDERER_VK`) compile GLSL from `renderer/vk/shaders/`
to SPIR-V with `glslc` and embed it as `u32` arrays:
`ember_add_shaders(<target> SOURCES a.vert a.frag)` writes `<bin>/shaders/a.vert.spv.inc` (the
words as a comma-separated list, `glslc -mfmt=num`), included inside a `constexpr u32` array
initializer. `glslc` comes from shaderc (Homebrew) or the Vulkan SDK (`$VULKAN_SDK/bin`). Vulkan
itself is loaded at runtime by volk (`ember_volk`, built from `external/volk` with the
Vulkan-Headers submodule, in Vulkan builds only), so nothing links against a Vulkan SDK.

**Boot splash.** `ember_add_splash_image(<target> NAME MyGame IMAGE splash.png [BACKGROUND r,g,b]
[PUBLIC])` runs `ember-tex splash` (`tools/crates/ember-tex`, built once per build tree with
`cargo build --release --locked` into `<bin>/tools/ember`, as oxide-vusl is; D-64) when the image
or the tool changes: it fits the image into 512×192, quantizes it to 256 colours (median cut,
Floyd-Steinberg) and writes `<bin>/splash/my_game.splash.{cpp,hpp}` defining
`ember::splash::kMyGame` (indices and a CSM1-ordered PSMCT32 palette, 64-byte aligned), on every
platform. The engine bakes `kEmber` from `docs/images/ember-engine-logo.png` in PS2 builds
(rendering.md §1.1, D-56).

**Materials.** `ember_add_material(<target> NAME Bricks COLOR <file> NORMAL <file> [SIZE 512]
[PUBLIC])` (`cmake/EmberTex.cmake`) runs `ember-tex material` when a map or the tool changes: the
colour map and the NormalGL map resized to SIZE x SIZE, a 256-colour k-means palette with an index a
texel, and 256 k-means normals with an index a texel, written as
`<bin>/material/bricks.material.{cpp,hpp}` defining `ember::material::kBricks`, a
`renderer::MaterialImage` (D-64). About 1.8 MB of generated C++ a 512 x 512 material.

**Displacement maps.** `ember_add_displacement(<target> NAME Bricks HEIGHT <file> [SIZE 512]
[DEPTH 0.06] [EDGE_FADE 0.0625] [PUBLIC])` (`cmake/EmberTex.cmake`) runs `ember-tex displacement`
when the height map or the tool changes: a surface's height-map points at four levels (1, 2, 4 and 8
quads a patch side, 8 x 8 patches), each point its height and two gradients as V4_16, the heights
fading to 0 over EDGE_FADE of the side; and the relief those points leave out at SIZE x SIZE, as 256
k-means normals made at DEPTH (the displacement at height 1 over the side) with an index a texel.
It writes `<bin>/displacement/bricks.displacement.{cpp,hpp}` defining `ember::displacement::kBricks`,
a `renderer::DisplacementImage` (D-66): about 1.1 MB of generated C++ at 512.

**Asset cooking.** `ember_cook_assets(TARGET game SOURCE assets/ OUTPUT build/cooked/)` runs
`ember-cook` incrementally ([tools.md](tools.md)).

## 4. Consuming Ember as a git submodule

A game repository includes Ember as a git submodule in a directory named `ember`:

```
my-game/
├── CMakeLists.txt          # add_subdirectory(external/ember)
├── external/ember/         # git submodule → the Ember repo
└── src/...                 # #include "ember/engine/renderer.hpp"
```

- **Includes** always carry the `ember/` prefix (`#include "ember/engine/sys/fs.hpp"`), so they
  cannot clash with a game's own `engine/` or `sys/` folders. The include root is the
  directory *containing* the checkout: `external/` in a game, the parent directory when Ember is
  built standalone. `CMakeLists.txt` stops with a clear message if the checkout directory is
  not named `ember`.
- **Everything is target-based.** `ember::engine` is a static library that exports its include
  root, defines and flags as `PUBLIC`/`INTERFACE`. Ember never sets global `CMAKE_CXX_FLAGS`.
- **Options** all have the `EMBER_` prefix. `PROJECT_IS_TOP_LEVEL` decides whether tests,
  samples and tools get built. A game gets the engine library plus the CMake helpers:
  `ember_add_vu_programs`, `ember_embed_irx`, `ember_add_game_executable` and
  `ember_cook_assets`.
- **Toolchain.** A game picks the toolchain with
  `-DCMAKE_TOOLCHAIN_FILE=external/ember/cmake/toolchains/ps2-ee.cmake`, or uses presets that
  include Ember's preset file.
- **Dogfooding.** `samples/third-person-game` builds through the same public API
  (`ember_add_game_executable`), so the sample exercises the submodule workflow.

```cmake
# my-game/CMakeLists.txt
cmake_minimum_required(VERSION 3.25)
project(my_game CXX)
add_subdirectory(external/ember)
ember_add_game_executable(my_game
    SOURCES src/main.cpp src/player.cpp
    ASSETS  assets/
    STACK_SIZE 262144)
```

## 5. Continuous integration

GitHub Actions. Changes that touch only documentation skip CI (`paths-ignore: docs/**, *.md`).

| Workflow | Jobs |
|---|---|
| `engine.yml` | **ps2**: builds all 5 PS2 presets plus the IOP sub-build, in the `ghcr.io/ps2dev/ps2sdk` image pinned by digest, with Rust installed for oxide-vusl. **pc-linux**: `pc-debug`, `pc-asan` (runs unit tests and smoketests), `pc-coverage` (core line coverage, fails below 90%), `pc-release`. **pc-macos**, **pc-windows**: debug and release builds plus unit tests. **ps2-tests**: runs the unit-test ELF in headless PCSX2 through `ember-run` once that is stable (milestone M1+) |
| `tools.yml` | `cargo fmt --check`, `cargo clippy --all-targets -- -D warnings`, `cargo test`; checks that generated format headers are up to date |

Other rules:
- `ember-lint` runs in the engine workflow and enforces the banned-API list in
  [core.md](core.md).
- On macOS, APFS is case-insensitive by default and can hide path-case bugs; the Linux job
  catches them.
