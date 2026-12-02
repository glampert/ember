## Goal

A PlayStation2 (PS2) native game engine, written in modern C++.
This is professional-grade software that needs to be stable, fully-tested,
and real-world deployable. No hacks, no shortcuts - solid as a rock.

## Name

Ember Engine (a play on EE, the PlayStation2's main CPU core).

## Targets

- PS2 as the main target platform.
- Desktop PC (Window/MacOS/Linux) as a development host and testing platform.

## Core Design Principles

- Optimized for the PS2 target: 32MB RAM, 4MB VRAM, Single Core main CPU, parallel Vector Unit coprocessors.
- Low-cost abstractions, no C++ exception, no C++ RTTI, single-precision floating point only. EE FPU has no NAN/INF.
- Engine built from the ground up to support async streaming of data from slow media (ubd, disc, hdd).
- PS2 VRAM as a staging area for textures before render, textures stay resident in main RAM until streamed out.
- Engine file formats optimized for the PS2 (VIF packed geometry, palettized 4/8bit textures, adpcm audio).
  PC target converts on load to friendly formats.
- 60fps NTSC, 50fps PAL performance target.
- Support for high resolution rendering on the PS2 (720p/1080i): h-sync hi-res "beam racing" strip rendering.
- Minimal entity component framework, Data Oriented approach, performance focused without excessive complexity.
- Fast binary data formats for quick loading on the PS2.

## Modules and Features

- Rendering, audio, video playback, entity component framework, asset streaming, PS2-optimized asset data formats.
- Doom 3 PS2 / Renderware inspired renderer (https://github.com/glampert/doom3-bfg-ps2).
- Asset streaming / async file IO.
- Multiple resolutions and framebuffer formats support, switching dynamically between them at runtime.
- Custom IOP audio server module, avoiding the EE round trips, plays ADPCM sounds.
- Native IPU MPEG video playback.
- Controller and debug keyboard support. Input recording and playback for smoketesting.
- ImGUI debug UI, with controller support for navigation.
- RAII wrappers for low-level PS2 SDK library primitives (e.g. Semaphores and Threads).
- IOP modules manager/loader.
- File IO abstraction layer, to handle USB/HDD/CD/MC seamlessly. Single API covers everything.
- Optimized memory allocator, derived from Doom 3 PS2's allocator. Streaming heap with defragmentation support.
- Customizable main thread stack size (set at build time).
- Simple logging and error reporting API, using C-style format strings (annotated with compiler checkers). Can be fully stripped in profile/release (empty forceinline functions).
- Small inlined math library with Vec2, Vec3, Vec4 (aligned), Mat4 (aligned). Replacement for all C-math functions.
- JSON reader/writer for config files, MCP, debug data.

# Engine Tech Stack

- Modern C++, clean and idiomatic. Strict warnings enabled, warnings as errors.
- `-std=gnu++20 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-strict-aliasing`.
- "Fast math"-like mode: `-fno-math-errno -fno-trapping-math -fno-signed-zeros`.
- ImGui for debug and developer UI. Optionally compiled out of Release/Profile builds.
- Minimal standard library use: avoid containers that allocate memory, use algorithm, unique_ptr, non-allocating helpers freely.
- Minimal home grown container library: hashing, linear probed hash-map, fixed-size object pool with dynamically allocated storage. Other structures added as needed.
- PS2: GCC compiler, ps2dev sdk, CMake project if we can make it work with the sdk, plain makefiles otherwise.
- PC: Clang compiler, CMake project, Vulkan rendering backend, miniaudio (https://github.com/mackron/miniaudio) and glfw (https://github.com/glfw/glfw)

## Tooling Tech Stack

- Tools will be written in Rust.
- Use latest stable Rust and Cargo.
- Oxide-vcl (https://github.com/glampert/oxide-vcl) for the PS2 VU programs.

## Dev Workflow

- Testing is very important. Unit tests that can run on host (PC) and target (PS2).
  Smoketests that load whole scenes and test engine modules should also be present.
  Host tests should run under address sanitizer/ub sanitizer as well. We'll build a
  minimal unit testing framework for this that does not require C++ exceptions and works on the PS2.
- AGENTS.md/CLAUDE.md and relevant skills to support development, and contain concrete development guidelines.
- An MCP server tool to support automation on host, later allowing the host machine to talk to a running instance
  of the engine on the target via network/ps2link.

## Build Configurations

- Debug: unoptimized (on PC -O0, on PS2 kept at -O2 for reasonable perf) with all debug and profiling machinery.
- Profile: optimized (-O3) with profiling machinery and some debug features.
- Profile_LTO: Profile with Link Time Optimization.
- Release: optimized (-O3) no profiling or debug machinery.
- Release_LTO: Release with Link Time Optimization.
- CI builds all targets and tools on non-doc check-ins, runs host unit tests and tools tests.

## Project Structure

assets/   -> game assets that ship with the engine
build/    -> build artifacts, not tracked
docs/     -> engine documentation, plans
external/ -> third party code and libraries
tools/    -> Rust host tools, python scripts, etc
samples/  -> sample games / projects
engine/   -> ember engine source code for all platforms
             common code shared by target and host at this level
             ps2/ PS2 specific backend code
             pc/ macos/win/linux per platform for platform-specific code
             tests/ engine unit tests and smoketests

## Naming Conventions and Coding Style

### C++
- Rust-inspired naming convention: `snake_case` for namespaces, functions and variables.
- `PascalCase` for type names (classes, structs, enums, unions, typedefs).
- `UPPER_CASE` macros. Compile target macros are always defined to either 0 or 1 (no `#ifdef`, compiled with `-Wundef`).
- `constexpr`/compile time constants and unscoped enumeration: `kMyConstant`.
- Scoped enum constants: `PascalCase`, no prefix.
- private/protected class members prefixed with `m_`. Public members no prefix.
- `Type* variable`, `Type& variable`.
- One namespace for the whole engine: `namespace ember`.

Common utilities and code shared by PS2 and PC live at the top level `ember` namespace.
Large modules have their own namespace to group functionality. E.g.:
```
ember::gfx
ember::gfx::gs
ember::gfx::dma
ember::gfx::vu
ember::gfx::vram

ember::sys
ember::sys::fs
ember::sys::iop
ember::sys::input
```

In general each module lives in a folder named the same as its namespace, minus the platform part:
```
ember/engine/ps2/gfx
ember/engine/ps2/gfx/gs
ember/engine/ps2/gfx/dma
ember/engine/ps2/gfx/vu
ember/engine/ps2/gfx/vram

ember/engine/ps2/sys
ember/engine/ps2/sys/fs
ember/engine/ps2/sys/iop
ember/engine/ps2/sys/input
```

Platform headers expose the active platform based on build config:
```
// ember/engine/gfx.hpp
#if EMBER_PLATFORM_PS2
  #include "engine/ps2/gfx.hpp" // public PS2 gfx
#elif EMBER_PLATFORM_PC
  #include "engine/pc/gfx.hpp"  // public PC gfx
#endif
```

### Rust
Standard Rust naming conventions and style.
All Rust code auto-formatted with rustfmt, passes all clippy lints.

## Other Components

### Rendering
- Split into two main modules:
  - `gfx`: Low-level graphics for the platform: PS2 / Vulkan. No common public API, only called internally by `renderer`.
  - `renderer`: High-level rendering abstraction layer. Deals in terms of Models, Meshes, Textures and World geometry.
    Has its own platform layer that calls into `gfx`.
- Skinned meshes for animated entities.
- Uses VU0/scratch-pad, inspired by Doom3 PS2 / Renderware Sky2.
- Particles simulated on the VUs.

### Asset Management and World Streaming
High-level layer that calls into `sys::fs` to load/stream game assets on demand.
Understand the game file formats and performs load time conversion for PC host compatibility.

### World/Scene
Manages entities and their components and a logical game world and simulation.

### Physics
Game physics simulation layer: Collisions, bounds.

### Other

- Audio.
- Network/MCP connector.
- Math library.
- Input library.
- Common containers/hashing/log/helpers.
