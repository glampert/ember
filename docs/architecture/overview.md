# Ember Engine: Architecture Overview

Ember is a PlayStation 2 game engine in modern C++. The PC build (Windows, macOS, Linux) is
the development host and test platform. The vision, principles and conventions are in
[design.md](../design.md). This set of documents turns that vision into a concrete architecture.
It builds on two PS2 ports whose tech Ember carries forward:

- **quake2-ps2** (github.com/glampert/quake2-ps2): VUSL/oxide-vcl VU1 pipeline, 720p/1080i
  beam-racing strips, libpad and USB keyboard input, IOP boot, own ISO9660 disc reader, async
  loader, save system (memory card and drive devices, slot archives, miniz), `.pkz` packs.
- **doom3-bfg-ps2** (github.com/glampert/doom3-bfg-ps2): the rendering architecture plan
  (scratchpad display list, pipelined frames, VU1 program manager with a resident clipper,
  GSTX v2 textures, Belady VRAM planner, framebuffer profiles), the heap allocator (small slabs,
  TLSF, tag ledgers), `aio`, the frame log and GPU sampler, and the PCSX2 test runners.
- The PS2Docs `LESSONS_LEARNED.md` handbook and both repos' `.claude/rules/*.md`.

## Document map

| Document | Scope |
|---|---|
| [game.md](game.md) | The game framework: `Game`, the engine-owned main loop, platform setup |
| [build.md](build.md) | Repository layout, CMake build, configurations, using Ember as a submodule, CI |
| [core.md](core.md) | Types, assert/log, memory allocators, containers, hashing, math, JSON, profiling |
| [system.md](system.md) | Threads and kernel primitives, IOP modules, file IO, save storage, input |
| [rendering.md](rendering.md) | Low-level `gfx` (GS, DMA, VIF, VU, VRAM, hi-res) and the `renderer` |
| [streaming.md](streaming.md) | Cooked asset formats, packages, the asset manager, streaming, PC conversion |
| [audio-video.md](audio-video.md) | The custom IOP audio server, video playback through the IPU |
| [world.md](world.md) | Entity component framework, systems, physics, camera |
| [debug-and-testing.md](debug-and-testing.md) | ImGui, debug link and MCP, unit tests and smoketests |
| [tools.md](tools.md) | The Rust tool workspace (cooker, runner, MCP server, profiler) |
| [budgets.md](budgets.md) | EE RAM, VRAM, VU1, IOP, SPU2 and frame-time budgets |
| [../roadmap.md](../roadmap.md) | Milestones, task lists, acceptance gates |
| [../decisions.md](../decisions.md) | Decision log, risks, open questions |
| [../reuse.md](../reuse.md) | What gets ported from the earlier PS2 ports, and the provenance rules |

## 1. Layering

```
┌──────────────────── samples/third-person-game (game code) ───────────────────────┐
├──────────────────────────────────────────────────────────────────────────────────┤
│  game  Game interface · EMBER_IMPL_GAME_MAIN · frame loop · platform setup        │
├──────────────────────────────────────────────────────────────────────────────────┤
│  world (ECS)      physics       debug (ImGui, debug draw, overlays)              │
├──────────────────────────────────────────────────────────────────────────────────┤
│  renderer         audio         video         assets (streaming)     net (link)  │
├──────────────────────────────────────────────────────────────────────────────────┤
│  gfx  ps2: gs · dma · vif · vu · vram · hires     pc: vk                         │
│  sys  thread · iop · fs · save · input · time                                    │
├──────────────────────────────────────────────────────────────────────────────────┤
│  core  types · assert/log · mem · containers · hash · math · json · profile · test│
├──────────────────────────────────────────────────────────────────────────────────┤
│  ps2sdk (kernel, libpad, fileXio, libcdvd, libmc, ps2ip)  │ glfw · Vulkan · miniaudio│
└──────────────────────────────────────────────────────────────────────────────────┘
```

Dependency rules:
- A layer depends only on layers below it.
- `gfx` has **no common public API** and only `renderer` calls it. The ImGui backend draws
  through `renderer`'s 2D path, not through `gfx`.
- The custom IOP module `ember_audio.irx` is reached only through `audio`.
- Game code implements `game::Game` and uses `world`, `renderer`, `audio`, `assets`,
  `sys::input` and `sys::save`. It never uses `gfx` or the IOP directly, and has no `main()` or
  platform code of its own ([game.md](game.md)).

### Namespaces

There is one engine namespace, `ember`. Common utilities sit directly in it. Large modules get
their own nested namespace:

```
ember                  core types, containers, hashing, math types, fatal_error
ember::log             logging
ember::mem             allocators, tags, streaming heap
ember::math            scalar math functions (replace <cmath>)
ember::json            JSON reader/writer
ember::profile         CPU markers, frame log
ember::test            unit test framework
ember::sys             threads, semaphores, time
ember::sys::cmdline    command line (main's saved arguments)
ember::sys::iop        IOP module manager (EE side)
ember::sys::fs         file IO, async reader
ember::sys::save       save game storage
ember::sys::input      pads, keyboard, record/playback
ember::gfx::gs|dma|vif|vu|vram|hires    PS2 low-level graphics
ember::gfx::vk         PC Vulkan low-level graphics
ember::renderer        high-level rendering
ember::assets          asset manager, packages, formats
ember::audio           audio system
ember::video           movie playback
ember::world           entities, components, systems
ember::physics         collision and simulation
ember::debug           ImGui layer, debug draw, overlays
ember::net             debug link
```

## 2. PS2 hardware data flow

```
 Disc / USB / HDD / MC
        │
        ▼
 ┌─────────────┐  SIF DMA (64-B aligned)   ┌──────────────────────────┐
 │ IOP  2 MiB  │ ────────────────────────▶ │ EE RAM 32 MiB            │
 │ fileXio,    │ ◀──── 1 async RPC/frame ── │  streaming heap, chains  │
 │ ember_audio │                           │  scratchpad 16 KiB (SPR) │
 └─────┬───────┘                           └──┬──────────┬────────────┘
       │ ADPCM voices/streams      fromSPR→ring│          │IPU (MPEG-1/2 → RGBA)
       ▼                                       ▼          ▼
 ┌─────────────┐                  DMA ch1 VIF1 ──▶ VU1 16K/16K ──PATH1──▶ ┌──────────┐
 │ SPU2  2 MiB │                  PATH2 DIRECT (state, image) ──────────▶ │ GS 4 MiB │──▶ TV
 └─────────────┘                  VU0 macro mode (matrices, culling)      └──────────┘
```

- **EE RAM** is where assets live. GS VRAM is only a staging area: textures stay resident in
  EE RAM until they are streamed out, and are uploaded to VRAM per pass as needed.
- **The display list** is built in the scratchpad and drained to main RAM by `fromSPR` DMA, so
  the EE never writes the chain through the cache.
- **Audio** runs on the IOP. The EE sends one batch of commands per frame and reads back a
  status block. Music streams are read by the IOP straight from the device.

## 3. Frame timeline

The PS2 frame runs with one frame of latency. This is the pipelined model from doom3-bfg-ps2,
targeting 60 Hz NTSC and 50 Hz PAL.

```
vsync        |0               |1               |2               |3
EE main      [in|audio|sim 1|anim|cull|build 1]·[in|audio|sim 2|...|build 2]·
EE loader        ░░░ runs only while main sleeps (vsync wait, aio wait) ░░░
DMA/VU1/GS                     [ draw chain 1 ............]  [ draw chain 2 ...
display      [ fb A: frame 0  ][ fb B: frame 1 ][ fb A: frame 2 ]
             kick(N+1) first waits FINISH(N), then flips N at the next vsync of either field
```

- There are two chain rings and two frame arenas. The EE waits for the GS only at the kick
  boundary.
- The vsync wait **sleeps** on a semaphore signalled from the VBLANK interrupt handler. The EE
  kernel does not time-slice, so this sleep is what gives the loader thread CPU time.
- A late frame slips one vsync (60 → 30 for that frame). Gameplay runs on a fixed 60/50 Hz tick
  and does not depend on frame timing.

## 4. Platform dispatch

Platform headers expose the active platform based on the build configuration. This is the
pattern from [design.md](../design.md):

```cpp
// engine/gfx.hpp
#pragma once
#include "ember/engine/config.hpp"
#if EMBER_PLATFORM_PS2
    #include "ember/engine/ps2/gfx.hpp"   // public PS2 gfx
#elif EMBER_PLATFORM_PC
    #include "ember/engine/pc/gfx.hpp"    // public PC gfx
#else
    #error "No platform selected"
#endif
```

Some modules have a common API: `renderer::Backend`, `audio::Device`, and the `sys::fs`
devices. They use the same class and member names on every platform, and the dispatch header
picks the right one. There are no virtuals and no concepts here. If a platform is missing a
member, the calling code fails to compile.

Include paths always carry the `ember/` prefix so that a game that uses Ember as a git
submodule never gets name clashes ([build.md §4](build.md#4-consuming-ember-as-a-git-submodule)).
