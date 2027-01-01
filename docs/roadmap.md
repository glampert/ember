# Ember Roadmap

Milestones build toward two vertical slices of `samples/third-person-game`. Each milestone ends
with an **acceptance gate**. A gate passes only when its checks run in CI on PC, in PCSX2, and
on real PS2 hardware wherever performance or hardware behaviour is involved. The architecture
is in [architecture/overview.md](architecture/overview.md); decisions are in
[decisions.md](decisions.md).

```
M0 Foundations ─▶ M1 Core ─▶ M2 System ─▶ M3 Low-level gfx ─▶ M4 Assets v1 ─▶ M5 Renderer v1 ─▶ M6 World/anim/physics
                                                                   │                                   │
                                                                   └─▶ M7 Audio (parallel after M4) ───┤
                                                                                                       ▼
                                                              ★ Slice v1: third-person-game (resident level + SFX) ★
                                                                                                       ▼
                         M8 Renderer v2 ─▶ M9 Streaming heap · level streaming · video
                                                                   ▼
                                     ★ Slice v2: multi-section streamed level ★ ─▶ M10 Hi-res ─▶ M11 Ship hardening
```

---

## M0: Foundations

The git repo and these documents already exist.

- [x] `LICENSE-MIT` + `LICENSE-APACHE`, `README.md`.
- [x] Submodules in `external/`: imgui, glfw, miniaudio, miniz, volk, Vulkan-Headers,
      VulkanMemoryAllocator, pl_mpeg, oxide-vcl (pinned commits).
- [x] CMake: `cmake/toolchains/ps2-ee.cmake`; `EmberOptions`, `EmberWarnings`, `EmberVu`,
      `EmberIrx`, `EmberGame`, `EmberTests`; `CMakePresets.json` with every preset in
      [build.md](architecture/build.md), plus workflow presets (configure + build in one command).
      `ps2-iop.cmake` moved to M7, where the first IRX needs it.
- [x] Submodule-ready layout: the `ember/` include prefix, a check of the checkout directory
      name, target-scoped flags, `PROJECT_IS_TOP_LEVEL` gating.
- [x] `engine/config.hpp`, `engine/types.hpp`, a minimal `assert.hpp`/`log.hpp`.
- [x] Minimal test framework and runner (`EMBER_TEST`, `EMBER_TESTS_DONE` marker).
- [x] Hello programs: `samples/hello-triangle`. On PS2 it clears the screen, draws a VU1 triangle
      and logs in PCSX2; on PC it opens a window.
- [x] oxide-vusl custom command builds a VU program (hello-triangle's triangle); IRX embedding works
      with one module (`libsd.irx`, started from `.bootdata` in PCSX2).
- [x] `AGENTS.md`, `CLAUDE.md` (→ AGENTS.md).
- [x] `.claude/rules/*.md`, seeded from both ports' rules and LESSONS_LEARNED and rewritten for
      Ember.
- [x] Skills: build, test, run, vu-program, new-module. (capture arrives with VRAM capture in M3,
      cook with the cooker in M4.)
- [x] Cargo workspace skeleton; `ember-run` v0 (PC + PCSX2 launch, marker parsing); `ember-lint`
      (banned headers, `double`, `#ifdef` on `EMBER_*`).
- [x] CI: `engine.yml` (ps2 container pinned by digest; Linux/macOS/Windows clang) and
      `tools.yml`; docs-only changes skip CI.
- [x] VS Code: IntelliSense configurations (PS2, PC), Shift+Cmd+B builds everything, F5 runs a
      sample in PCSX2 or under lldb on PC.

**Gate**
- [x] All 5 PS2 presets and the PC presets build in CI.
  *`engine.yml` run 51965492952 on `main`: all 5 PS2 presets; all 7 PC presets on Linux, with their
  unit tests; `pc-debug` on macOS and Windows; ember-lint. The LTO presets first crashed in the
  tests' static initializers (const `EMBER_TEST` registrars written after construction).*
- [x] A test ELF reports `EMBER_TESTS_DONE passed=N failed=0` in PCSX2, and on PC under `pc-asan`.
  *Done: 13/13 in PCSX2 via `ember-run test`, and 13/13 under `pc-asan`.*

## M0.5: Game framework (tangent before M1)

Samples and games carry no platform code ([architecture/game.md](architecture/game.md), D-26 to
D-31). The renderer slice it needs is pulled forward from M3.

- [x] `ember::game`: `Game` interface, `EMBER_IMPL_GAME_MAIN`, the frame loop, `--frames N`.
- [x] `sys::Window` (glfw on PC, no-op on PS2).
- [x] `renderer::Renderer` + `Canvas::triangles` + clear colour; `Vec2` and `Color` (native-scale
      alpha).
- [x] PS2 backend on libgraph/libdraw/packet2/libdma; `vu1progs/canvas_triangles.vusl`.
      (M3 replaced the libraries with Ember's own `gfx` layer, D-55.)
- [x] PC backend: minimal Vulkan (volk, swapchain, one pipeline), `ember_add_shaders` (`glslc`).
- [x] hello-triangle rewritten as one `main.cpp`; `libsd` dropped from it.
- [x] Unit tests: canvas, batching, colour, game.

**Gate**
- [x] hello-triangle runs from the same source on PS2 (PCSX2) and PC, showing the same picture.
  *PCSX2: 600 frames in 10.0 s (60 Hz). PC (macOS, MoltenVK): 120 frames, 0 validation messages,
  clean under ASan. Picture confirmed by eye on both.*
- [x] Unit tests pass under `pc-asan` and in PCSX2; every preset builds.
  *Done: 23/23 in PCSX2 and under `pc-asan`; all 11 presets build locally.*

## M1: Core

- [x] Types, attributes, `Qword`, `copy_qword`/`store_qword`, `count_leading_zeros`
      (`engine/qword.hpp`, `engine/bits.hpp`).
- [x] Assert, log (sinks, channels, runtime level/channel filters, compile-out), `fatal_error`.
      The log-file sink arrived with `fs` (M2); the fatal screen with the M2 crash reports (D-51).
- [x] `mem`:
  - small tier + TLSF, tags and ledgers, poison checks (port from doom3-bfg-ps2);
  - `Alignment`, `LinearArena`, `DeferredObject`, `enter_main`;
  - the `_ps2sdk_memory_init` hook, libc and `operator new` overrides, `.bootdata` past `_end`
    (D-33 to D-37); the stress test returns every ledger to baseline (PC and PCSX2).
- [x] Containers: `Array`, `FixedArray`, `RingBuffer`, `BitArray`, `FixedString`,
      `IntrusiveList`, `HashMap`, `Pool`/`Handle` (`engine/containers/`; full is a Debug assert,
      D-38).
- [x] Hashing: FNV-1a 32/64, murmur fmix, `StringId` (Debug name table, collisions fatal).
- [x] Math: types, scalar replacements (same polynomials on both platforms), VU0 macro-mode
      routines with on-target tests (`engine/math/`, `engine/ps2/math/vu0.hpp`; projection
      convention D-39, `-ffp-contract=off` D-40). Hardware accuracy column pending the gate.
- [x] JSON reader/writer with its own float parsing (`engine/json/`, `engine/float_conv.hpp`;
      exact and identical on both platforms, D-41).
- [x] Time (`engine/time/`: `now()` and `cycles()`, D-42), `EMBER_PROFILE_SCOPE` and
      `FrameProfiler` (`engine/profile/`), with the game loop's scopes and exit report.

**Gate**
- [x] At least 90% line coverage of core on host.
  *Done: 92.0% (5184/5633 lines) under `pc-coverage` (D-43), checked in CI.*
- [ ] Every core test passes on PC (`pc-asan`), in PCSX2 and on hardware.
  *PC and PCSX2: every test passes (347 in ps2-debug as of M2). Hardware runs are deferred with
  the other console gates.*
- [x] Math results match between EE and host within documented tolerances.
  *Golden values from target runs (`math/*_tests.cpp`), checked on PC and in PCSX2.*
- [x] A heap stress test (random alloc/free, mixed sizes and alignments) returns all ledgers to
  baseline. *PC and PCSX2.*

## M2: System

- [x] Thread, Semaphore, Mutex, ScopedLock, InterruptHandler, Alarm (RAII); thread priority
      contract (`engine/sys/thread.hpp`, `engine/ps2/sys/interrupt.hpp`, D-44). The minimal
      renderer's vsync wait sleeps on a VBLANK semaphore.
- [x] `iop::ModuleManager`: boot profiles (HostFs, Usb, Hdd, Disc), sbv patches, resident
      module probe, `release_boot_data` (`engine/sys/boot.hpp`, `engine/ps2/sys/iop/`, D-46).
      Drivers only: finding data on a drive is `fs`'s.
- [x] `fs` core (`engine/sys/fs.hpp`, D-47):
  - mounts, the data root search (host, USB, HDD) and `data/`/`user/`;
  - `ReadFile`/`WriteFile`, the log file;
  - `AsyncReader` with priorities, gathered reads and cancellation; `samples/fs-soak`.
- [x] `fs` disc device (D-48): a shared ISO9660 `DiscReader` over `sceCdRead` (quake2-ps2
      `cdvd_device`), no `user/` on a disc; `scripts/make_iso.py`; ember-run boots an `.iso`.
- [x] `fs` memory card device (D-49): both MEMORY CARD slots through libmc, probed and listed
      with a state and a generation, blank cards formatted; virtual cards for PC tests;
      `scripts/make_memcard.py` scratch cards for PCSX2.
- [x] `sys::save::SaveStorage` (D-49): asynchronous on a save thread made by its first request;
      slot archive, `engine/compression/` (miniz), CRC, A/B writes, icons from an
      `IconGenerator`; file device on PC and PS2 drives; `samples/save-test`.
- [x] Input (D-50): `Pads` in both ports with rumble, dead zone and `invert_y`; opt-in
      `Keyboard` (`IRX_MODULES ps2kbd`); glfw gamepads and keys on PC; `samples/input-test`.
- [x] `InputRecorder`/`InputPlayer` (D-53): `.einp` recordings driven by `game::run` through the
      game's input hook, optional per-frame state hashes, synthetic input; `samples/replay-test`.
- [x] Crash reports (D-51), PS2, each behind a switch (off in Release): EE exception handler,
      call stack collector, debug screen; symbolization in `ember-run`; `samples/crash-test`.
      Graphics path dumps (D-52): renderer wait deadlines, registers, chain trail, VU1 memory.
- `ember-mcp` v0 moved to M5: it is most useful once rendering and VRAM capture exist.

**Gate**
- [x] Boots from USB, HDD, a disc image, and `host:` in PCSX2.
- [ ] Async read soak test: 1 GiB of random reads with checksums, on USB and HDD. Met in PCSX2
  on `host:` and, at reduced sizes, on the USB and HDD images (PCSX2's emulated USB moves
  ~155 KiB/s); the full 1 GiB on real drives is a console run.
- [x] Input record → replay produces identical per-frame state hashes.
  *PC, and PCSX2 in ps2-debug and ps2-profile: 600 synthetic frames, every hash matched in a
  second run; a perturbed run fails at its frame. ps2-release's recording is byte-identical to
  ps2-debug's (Release logs no verdict).*
- [x] Saves round-trip on memory card and file, including a simulated write failure (A/B recovery).
  Met in PCSX2 on scratch cards in either slot and both, and on the file device, with the
  write fault in every part of a copy (unit tests on PC and PCSX2, `samples/save-test`); a real
  card pulled by hand on a console is still to do.
- [x] With the keyboard disabled, its symbols are absent from the ELF (`nm`: only
  `samples/input-test` links `PS2KbdInit`).

## M3: Low-level graphics

- [x] `gs::Device`:
  - NTSC/PAL, field/frame and 480p modes;
  - the 3 frame formats × 2 depth formats, live `restart`;
  - sleeping vsync, boot splash, VRAM capture.
  *Done on Ember's own GS/GIF/VIF/DMA encoders, with libgraph, libdraw, packet2 and libdma gone
  (D-55); the splash is baked from a PNG at build time (D-56). Captures on both platforms
  (`--capture`); PCSX2 only so far, the display registers are a console check.*
- [x] `dma::DisplayList` + `ChainRing` (scratchpad, fromSPR drain, pipelined kick, fences, hang
      dump). *Ported from doom3-bfg-ps2 (D-58); pipelined by default, `--serial-frames`; the list
      runs in host tests with a memcpy drain.*
- [x] `vif` encoders (shared with host tests). *With GIF and DMA tag encoders and an interim
      `dma::ChainBuilder`; `ember-vif` mirrors them in M4.*
- [x] `vu::ProgramManager` with passthrough, clipper and a test Static program.
  *Resident and swap regions, the clipper library at 1464, uploads written into the frame's list
  (D-59); CanvasTriangles on the shared, double-buffered VU1 layout.*

The rest of M3 builds towards two samples modelled on maxsdk's `examples/bump` and
`examples/displace` (design reference only, D-60): a bump-mapped cube lit per texel through
per-frame palettes, and a displacement-mapped cube. Every feature they use is an engine feature on
both platforms. Each phase gets its own plan.

- [x] **R1. Textures, VRAM, the texture cache, per-frame palettes and sprites** (`vram::Allocator`;
      image upload path).
  - `gfx::vram::Allocator`, `UsePlan` and `TextureCache` (host-safe; rendering.md §1.5): textures
    live in EE RAM, each frame plans them in draw order and commits (uploads, evictions, repacks),
    mid-frame evictions by the furthest next use; uploads REF the pixels through the frame's list.
  - `Renderer::create_texture` (`Rgba32`, `Indexed8`), palettes (`create_palette`,
    `update_palette`; CLUT slots above the arena, CLD=1), `Canvas::sprite` and `rect` with
    `TextureFilter` and `TextureAddress` (moved in from R2).
  - PC: one sprite pipeline that maps texels as the GS does and filters after the palette lookup;
    the splash pipeline merged into it. `samples/texture-test --verify` on both platforms (D-61).
- [x] **R2. Minimal 2D and the debug overlay** (debug font, D-62).
  - `tools/crates/ember-font` bakes a BDF or Unifont hex font into an `Indexed8` atlas with a
    palette and metrics (`ember_add_font`); candidates compared at PS2 resolutions in
    `samples/font-test`; the engine's debug font is Terminus 16 Bold with a one-pixel shadow.
  - `Canvas::text` (printf-style, a sprite per glyph, scale, newlines) and `text_size`;
    `Renderer::create_font`, `debug_font()`. PS2 sprites skip unchanged TEX0/TEX1/CLAMP/PRIM, the
    PC reuses a sprite's descriptor set while its images stay the same.
  - `Renderer::stats()` (`FrameClock`: fps, frame period, max, work, over 30 frames) in every
    build, and `renderer::draw_stats`, drawn by any game with `--stats` or `Config::show_stats`.
- [x] **R3. Lit, textured, multi-pass 3D** (D-63).
  - `Camera`, static meshes (`StaticMeshDesc`, `create_static_mesh`, `make_cube_grid`), `Lights` (sky
    and ground ambient, a directional light, up to 4 point lights), `Material` (up to 3 passes:
    texture or palette, Modulate/Decal, blends `Opaque`, `Alpha`, `MultiplyDest` = Cd·As, `Add` =
    Cs·FIX + Cd), `draw_static_mesh(mesh, transform, material)`. Skinned meshes stay apart, later.
  - VU1 `StaticLit` (replaced StaticTest): transform, per-vertex light (`renderer/lighting.hpp`,
    the PC's `static_mesh.vert` the same), the clipper; a 43-qword draw header with each batch,
    each output window kicked once a pass behind that pass's A+D block.
  - Depth testing on both platforms (GEQUAL; later passes masked), 2D never depth tested. The PC
    rescales in the shader for blends above alpha 1.0 (rendering.md §2.6), so targets stay RGBA8.
  - The texture cache pins a draw's earlier textures while the next binds.
  - `samples/lit-cube`: the spinning lit cube, two passes, `--verify` on both platforms.
- [x] **R4. `ember-tex`, material subset** (D-64).
  - ember-splash folded in: `ember-tex splash` and `ember-tex material`, image decoding on the
    `image` crate.
  - `ember-tex material`: a 256-colour k-means palette and PSMT8 indices (no dither); 256
    spherical k-means normals and indices (NormalGL).
  - C++ output through `ember_add_material()` (`renderer::MaterialImage`) until M4's `.etex`.
  - ambientCG (CC0) colour and normal maps under `samples/bump-cube/assets/`;
    `samples/material-test --verify` draws and checks them on both platforms.
- [x] **R5. `samples/bump-cube`** (the gate scene, D-65).
  - Six faces of 8×8 grids (`make_cube_face`, `cube_face_frame`), three materials, a moving point
    light with fill and sky.
  - Each visible face's 256 palette normals lit on the EE every frame
    (`renderer::light_relief_palette`: alpha the relief ratio, RGB the highlight); three passes a
    face; a glow sprite at the light; the overlay; pad and key modes (bump, flat, light only).
  - Capture references on both platforms: `renderer::decode_png` and `compare_images`,
    `game::Smoketest` (`--smoketest`, `--bless`), `ember_add_game_references`, ember-run's
    reference staging and `--bless`. `EMBER_SMOKETEST` and `SmokeScene` follow with M4's scenes.
- [x] **R6. `samples/displace-cube`** (D-66).
  - `ember-tex displacement` (`ember_add_displacement`, `renderer::DisplacementImage`): a height
    map's points at levels 1, 2, 4 and 8, box-filtered per level with that level's gradients, the
    heights falling to 0 at the edges; the relief the finest level leaves out as 256 k-means
    normals; ambientCG's Bricks113A and PavingStones138 height maps under
    `samples/displace-cube/assets/`.
  - `Renderer::create_displaced_surface` and `draw_displaced_surface` (height, level, wire), one
    ordered list with the static meshes (`DrawMesh`); `renderer/displacement.hpp`'s reference;
    `scale_relief` takes the relief to the height drawn.
  - VU1 `Displace`: a patch's points displaced, renormalized, lit and projected a row at a time,
    sent as strips with ADC restarts or as triangles judged and clipped (the EE judges each patch
    on its bounds), kicked once a pass; StaticLit's header and lighting shared (`lit_draw.vush`).
    The PC's `displaced.vert` (lighting shared with `static_mesh.vert`, `lighting.glsl`) draws the
    same strips with primitive restart.
  - `samples/displace-cube`: modes Both, Displaced, Bump and Wire, the level, maxsdk's height pulse,
    a close eye whose near plane cuts patches; `--smoketest` on both platforms.
  *In PCSX2 (ps2-profile, 600 frames of Both at level 8, three faces, 24,576 triangles) it holds 60
  fps with the EE's render at 0.96 ms a frame (1.27 at most). The textures it draws (1056 KiB) stay
  resident, with no uploads after the first frame. The chain averages 141 KiB and peaks at 188 KiB
  of the ring's 256: each patch carries its 53-qword head. VU1's time is untimed there: from the
  program's schedule (13 + 93 cycles a point, plus the strips) three faces at level 8 come to about
  2 M cycles, near 7 ms of the frame; a console run decides. PCSX2 passes, not hardware.*
- [x] PC: Vulkan device, swapchain, frame contexts, pipelines, uploads.
  *`vk::Device`, `Swapchain`, `FrameContext`, `Buffer`, `Image`, `UploadQueue`, `Pipeline` on VMA
  (rendering.md §1.8). Frames draw into an own target at the PS2 canvas size by default and are
  scaled into a resizable window (D-57); the splash draws from the PS2's index data; headless
  device and backend tests. A depth-tested draw comes with the cube.*

**Gate**
- A spinning lit cube with a 2D overlay runs at 60 fps NTSC / 50 PAL on hardware.
  *The cube is `samples/bump-cube` (R5): textured, lit per texel, with the debug overlay. The
  displaced cube (R6, done) is outside the gate. In PCSX2 (ps2-profile, 600 frames)
  it holds 60 fps with the EE's render at 0.8 ms a frame (palettes lit and the chain built), but
  the cache uploads 304 KiB of textures a frame on average (1 MiB at most): three faces in view
  need 192 pages of 32/32's 162. PCSX2 times neither the EE (1.56× slower on a console) nor the
  GS, so the console run decides; if uploads miss, the materials go to `SIZE 256` or 32/16.*
- A mode-switch matrix test cycles every mode and format live without corruption.
  *`samples/display-test --verify`: 25 of 25 modes in PCSX2 (ps2-debug), each read back and
  compared whole with the pattern it drew. A console run, and eyes on the picture (no garbage
  between modes, DISPLAY position, 480p), are still to do.*
- A capture-compare smoketest passes on both platforms.
  *`bump-cube --smoketest` compares frames 60, 120 and 180 with references per platform: it passes
  on PC and in PCSX2 (ps2-debug), reruns matching exactly. The PS2 references are PCSX2's
  hardware renderer's until console captures replace them (D-65).*

## M4: Assets v1

Cooked assets replace the C++ that `ember_add_material`, `ember_add_displacement` and
`ember_add_font` generate today, and bring the meshes and the level the slice needs
([streaming.md](architecture/streaming.md), [tools.md](architecture/tools.md), D-8, D-15). M4
loads whole packages and keeps them resident: section streaming and `mem::StreamingHeap` are
M9's, so M4's loaders allocate with `mem::alloc` and a tag per asset type, behind an interface the
streaming heap can take over. Each phase gets its own plan.

- [x] **A1. `ember-formats` and the generated headers** (D-67).
  - `FileHeader` (magic, version, flags, payload bytes, payload hash), `AssetId` (FNV-1a 64 of
    the normalized source path, matching `engine/hash`), `AssetType`, and the `.epk` header,
    TOC and entry layouts, `#[repr(C)]` on bytemuck.
  - Codegen of `engine/assets/formats/generated/*.hpp` with `static_assert`s on size and field
    offsets, checked in; `ember-cook codegen --check` in `tools.yml`.
  - Version policy: every layout change bumps its version; the engine refuses a mismatch with a
    clear error.
  *Done: `ember-formats`, its derives and `ember-cook codegen`; `common.hpp` and `package.hpp`
  generated and checked; `asset_id` and `check_header` in the engine, tested against the Rust
  side's own byte and ID vectors on PC (`pc-asan`) and in PCSX2 (`ps2-debug`, 521 tests).*
- [x] **A2. Packages, the cooker driver and the C++ asset manager** (D-68).
  - `ember-pack`: sorted TOC, 2048-B aligned entries in the manifest's access order, a per-entry
    miniz decision (kept only when it saves enough; REF'd data stays raw unless the saving is
    large).
  - `ember-cook`: a JSON asset manifest, content-hash cache in `build/cache/`, dependencies
    between assets, parallel and deterministic; a CMake step (`ember_add_package`) that cooks a
    game's packages and stages them under `data/`.
  - C++ `engine/assets/`: `Package` (open, binary-search `find`), `AssetManager` (`mount`,
    `request`/`get`/`release`, `state`, `update`), `LoaderTable` per `AssetType` (no RTTI),
    reads through `fs::AsyncReader`, EE-side inflate in 32 KiB steps under a frame budget;
    `Mode::BlockingAtFence` for smoketests.
  - First payload: `.json` and a raw blob type, so the pipeline is tested end to end before any
    real format lands.
  *Done, with gathered reads (moved up from M9) and the engine's own `AsyncReader`, which
  fs-soak now uses. `samples/asset-test --verify` passes on PC and in PCSX2 (ps2-debug), streaming
  and blocking: one gathered read of three entries, one plain read, 181 KiB inflated; the unit tests
  (542 in PCSX2) mount packages the build cooks. Dependencies between assets wait for A3's
  materials. PCSX2 times no drive: USB and disc latency, what gathering is for, is a console run.*
- [x] **A3. `ember-gs`, `.etex` and the texture formats.**
  - `ember-gs`: the GS memory model (PSMCT32/16, PSMT8/4 swizzle, CSM1, block and page math,
    far-corner footprints; port of doom3-bfg-ps2's `gs_memory.cpp`), tested against
    `gs/texture_layout.hpp`'s sizes.
  - `.etex` (GSTX v2 lineage): the footprint as PSMCT32 rectangles, all mips and the CLUT,
    TEX0/MIPTBP cooked relative to block 0. `TextureCache` gains cooked images beside borrowed
    pixels: one relocating add at placement, uploads REF'd from the asset.
  - Formats: `Indexed4` (PSMT4, 16-entry palettes) and `Rgba5551` (PSMCT16; RGB565 sources become
    5551); mipmaps (MIPTBP1/2); `ember-tex` palettization to 4 or 8 bits by quality, mips, CLUT
    packing; each texture's fallback chain (≤ 32×32) as its own entry, resident while its
    package is mounted.
  - `Renderer::update_texture` (the PS2 cache re-uploads after the chains that REF the old
    pixels).
  - PC: `engine/assets/decode/gs_swizzle` (to R8 + palette, or RGBA8) for the loader, host tests
    and capture comparison.
  - bump-cube, material-test and displace-cube move from `ember_add_material` and
    `ember_add_displacement` to packages (`.emat` materials and `.edis` displacement maps), their
    references unchanged. If the M3 console run has
    settled bump-cube's uploads (`SIZE 256` or 32/16), the cooked materials follow it.
  *Done in PCSX2 and on PC (D-69, D-70, D-71), in five steps: the GS memory model, checked
  against the GS's own readback in PCSX2; Indexed4, Rgba5551, mip filters and per-pixel LOD (K per
  draw from texel density); `.etex` with its fallback entries, cooked uploads and the texture
  loader, the CLUT cooked as the slot's words; `.emat` and `.edis`, the three samples on packages
  with their references held (PC exactly; the PS2 references re-blessed for the sprite clip of
  f883f3a, up to 2 levels where a glow crosses the canvas edge). Indexed cooked textures are opaque
  for now. Open, for a console: the swizzle on a real GS, the GS's 5-to-8-bit expansion, mip
  selection and trilinear banding, large-ST precision with mips, the cooked files' D-cache
  write-back before their REFs, upload times, and the M3 question of bump-cube's uploads (now a
  `size` option in its manifest). Mipmapped mesh draws are tested at the register level only.*
- [ ] **A4. `ember-vif` and static meshes.**
  - `ember-vif`: a VIF packet builder and decoder mirroring `gfx::vif` bit for bit, checked
    against packets the C++ encoders write in a shared fixture.
  - `ember-mesh` (static): glTF 2.0 import, batches that fit StaticLit's VU1 buffers (sizes read
    from the program's reflection JSON, tools.md §3), strip index streams, s16 positions and
    4.12 UVs, bounds, material references to `.etex`; `.emdl`.
  - The engine draws a `.emdl` through StaticLit with its cooked batches REF'd as they are;
    the PC's `vif_decode` turns them into vertex and index buffers. A static sample model in a
    smoketest scene.
- [ ] **A5. Skinned meshes and animations.**
  - `ember-mesh` (skinned): skin partitions of ≤ 24 joints a batch, joint indices and weights in
    the batch layout a VU1 Skinned program will read; `.eanm`: sampled, quantized and
    compressed tracks.
  - The layout is designed with the Skinned program (as D-64 left displacement to R6): A5 writes
    the program's input contract and a host reference (CPU skinning in a unit test); the VU1
    program and drawing are M5's.
  - A CC0 character glTF with idle, walk, run and jump (source and license under `assets/`).
- [ ] **A6. `ember-world` and the graybox level.**
  - glTF scene → `.ewld` (one section for slice v1, static batches through `ember-mesh`, entity
    spawns from node `extras`) and `.ecol` (a quantized BVH over the collision triangles; the
    queries are M6's).
  - The graybox level for slice v1 (floors, ramps, stairs, platforms, obstacles) as a glTF under
    `samples/third-person-game/assets/`, cooked into its package.

**Gate**
- The graybox level and the character glTF cook; a no-op re-cook takes under 1 s.
- Both load on PS2 and PC.
- Cooker output round-trips through the C++ decoders in host tests.

## M5: Renderer v1

- [x] `renderer::Renderer` and `Canvas` (M0.5, grown through M3).
- [ ] `View`; sort keys and radix sort; frustum culling (VU0). *`vu0::frustum_cull` and its scalar
      reference exist (M1); the renderer does not cull yet.*
- [x] Pipelines StaticLit (vertex colours, sky/ground ambient, one directional + 4 point lights)
      and Sprite (M3 R1, R3), plus Displace (R6).
- [ ] Pipelines Static (unlit vertex colours), Skinned, Debug (`add_debug`).
- [x] Materials (pass tables, D-63); `TextureCache` with plan, repack and Belady eviction (M3 R1,
      D-61).
- [x] Bitmap fonts and HUD: the debug font, `Canvas::text`, the `--stats` overlay (M3 R2, D-62).
- [ ] `ember-mcp` v0 (moved from M2): an MCP server over `ember-run` and the logs, with VRAM
      captures (M3) so an agent can check a frame without a person looking.
- [x] Frame log (D-54, pulled forward): binary rows through an `Appender` and its
      BackgroundWriter, `--frame-log`, `EMBER_PROFILE_COUNTER`, decoded by `ember-prof summary`/`csv`.
      The log file flushes through the same writer; stdout is a sink, off on a standalone console.
- [ ] ImGui on both platforms with pad navigation; profiler, memory and VRAM windows; GPU
      sampler.

**Gate**
- The graybox level plus 8 skinned characters run at 60 fps NTSC / 50 PAL on hardware, in the
  32/16 profile.
- Frame-log stage budgets ([budgets.md](architecture/budgets.md)) are met.
- ImGui is fully navigable with a pad.
- `-O2` vs `-O3` code size and performance are measured and recorded (decision D-9).

## M6: World, animation, physics

- [ ] `world::World`, `ComponentStore`, `System` interface and phases, deferred destroy.
- [ ] Built-in components and systems ([world.md](architecture/world.md)).
- [ ] Level spawn from `.ewld`.
- [ ] `AnimationSystem`: clip sampling; idle/walk/run/jump blending; VU0 joint palettes.
- [ ] `physics::CollisionWorld` (static BVH, raycast, capsule sweep, overlap);
      `CharacterMover`.
- [ ] `FollowCameraSystem` (orbit, spring arm with a collision sweep, look-ahead).
- [ ] `samples/third-person-game` game code, built through `ember_add_game_executable`.

**Gate**
- Physics and ECS unit tests pass.
- A character-controller smoketest with recorded input passes: stairs, ramps, ledges, slopes.

## M7: Audio

Can start in parallel after M4; must finish before slice v1.

- [ ] `cmake/toolchains/ps2-iop.cmake` and the `iop` sub-build (moved from M0).
- [ ] `engine/ps2/iop_modules/ember_audio`:
  - RPC server and command ring;
  - voices, SPU2 RAM bank heap, streams with file reads on the IOP;
  - status DMA back to the EE.
- [ ] `audio::AudioSystem` (EE), `protocol.h`, 3D attenuation and pan.
- [ ] `ember-audio`: ADPCM encoder, banks, streams, loop points.
- [ ] `engine/assets/decode/adpcm` for the PC loader and host tests (moved from M4: it decodes
      what `ember-audio` encodes).
- [ ] PC miniaudio backend.

**Gate**
- A music stream plus 32 simultaneous SFX play with no EE stall over 0.5 ms.
- Streams survive loader contention on disc and on USB.
- A 1-hour soak shows no drift and no underrun.

## ★ Slice v1: `samples/third-person-game`

- An animated third-person character with idle/walk/run/jump, driven by the gamepad.
- A follow camera that orbits on the right stick and does not clip through walls.
- A graybox level with floors, ramps, stairs, platforms and obstacles, fully resident (no
  section streaming).
- Sound effects: footsteps keyed to the animation, jump and land sounds, ambient loops placed
  in the level as 3D emitters, and a music stream.
- A debug HUD and ImGui overlay.

**Acceptance**
- 60 fps NTSC / 50 fps PAL on real hardware.
- Boots from USB and HDD, and from `host:` in PCSX2.
- A recorded-input smoketest runs in CI on PC and in PCSX2, with capture compare.
- Memory ledgers return to baseline after unloading the level.

## M8: Renderer v2

- [ ] Lightmapped Static world (baked layers, intensity atlases + vertex chroma).
- [ ] Dynamic lightmap updates (quake2-ps2 style), budgeted per frame.
- [ ] Environment-map pass.
- [ ] VU1 particles (stateless emitters); VU0 micro-mode stateful particles as an experiment.
- [ ] Section/portal visibility.

**Gate**
- A lit showcase level runs at 60 fps.
- Dynamic-light page updates stay within their per-frame budget.

## M9: Streaming heap, level streaming, video

- [ ] `mem::StreamingHeap`: fenced compaction, pinning, relocation callbacks; stress tests.
- [ ] Section-based streaming with per-type budgets, prefetch of neighbour sections, the jump
      policy and logging of fallback mips.
- [ ] `ember-video` and the `.emv` container; `video::MoviePlayer` (IPU/libmpeg, audio through
      an ember_audio stream); pl_mpeg on PC.

**Gate**
- A large level streams from disc with the streaming heap at ≤ 18 MiB and no hitch over one
  frame.
- Fragmentation stays under 10% after 30 minutes.
- A movie plays at full rate with A/V sync on hardware.

## ★ Slice v2: streamed `third-person-game`

The graybox level grows and splits into several sections (e.g. courtyard → corridor → tower →
caves). Sections are connected through portals and doorways and stream in and out as the player
crosses them, together with their textures, models, collision, SFX banks and music. The
per-section budgets are set so that the whole level cannot be resident at once.

**Acceptance**
- A full traversal from USB and from a disc image completes with no hitch over one frame.
- Every section texture is on screen within its prefetch window; any frame that shows a
  fallback mip is logged.
- Memory ledgers and the streaming heap return to baseline after a round trip.
- A recorded-input smoketest of the full traversal runs on PC and in PCSX2.

## M10: Hi-res

- [ ] `gfx::hires::BeamRacer`: T1 H-blank counter and pass thread, ZBUF fixups,
      `StripClassifier`/skip tags.
- [ ] 720p and 1080i modes; watchdog fallback to 480p; hi-res content budget.
      *Brought forward without beam racing (D-72): double-buffered 720p and 1080i at full
      resolution without depth, `samples/hires-cube` switching live between 480i, 480p, 720p and
      1080i with a 15 s fallback to 480i, display-test's 27 modes; PC and PCSX2. Beam racing
      (depth back at full resolution), the content budget and the console run remain.*
- [ ] Captures composited from strips.

**Gate**
- Menus, a movie and slice v1 (reduced content) run stable for 1 hour on hardware at 720p.
- No torn strips.

## M11: Ship hardening

- [ ] `net::DebugLink` (PC first, then PS2 network); `ember-mcp` v1.
- [ ] LTO configurations measured; Release stripping verified (no log strings in the ELF).
- [ ] ISO mastering with access-order layout; disc boot tests.
- [ ] Full smoketest suite on hardware; documentation pass.

**Gate**
- Both slices pass their acceptance tests from a disc image on hardware.
- CI is green on all presets.
