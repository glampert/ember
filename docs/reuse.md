# Code Reuse and Provenance

Ember is dual-licensed MIT OR Apache-2.0 (decision D-1 in [decisions.md](decisions.md)). It
ports code from two earlier PS2 projects by the same author:

- **quake2-ps2**: github.com/glampert/quake2-ps2
- **doom3-bfg-ps2**: github.com/glampert/doom3-bfg-ps2

Both projects are GPL, because they are ports of id Software engines. Only code that the author
wrote for the PS2 backend can be relicensed and ported. Code derived from id's sources is never
copied; where Ember needs the same functionality, it is rewritten.

## Rules for porting a file

1. **Check provenance.** Confirm the file is the author's original PS2 backend code (normally
   under `src/ps2/` or `src/tools/`), not derived from id's code. If in doubt, rewrite it.
2. **Record it** in the table below: source repo, repo-relative path, and the commit it was
   taken from.
3. **Modernize while porting:**
   - Ember naming (snake_case functions, `m_` members, `k` constants);
   - the `ember` namespaces;
   - `mem::Tag` allocations;
   - `EMBER_*` 0/1 macros;
   - no raw kernel IDs (use the `sys` RAII wrappers).
4. **Replace the license header** with Ember's, keeping a "Derived from <repo>/<path>" note.
5. **Port its tests**, or write new ones; nothing lands untested.

Sources are always named as `repo: repo-relative path`, never as a path on a particular machine.

## Port map

| Source | Ember destination | Notes |
|---|---|---|
| doom3-bfg-ps2: `docs/plans/HEAP_ALLOCATOR.md`, `src/ps2/system/heap.{h,cpp}`, `heap_allocator.{h,cpp}`, `heap_small.cpp`, `heap_large.cpp` | `engine/mem/allocator*.{hpp,cpp}`, `heap.cpp`, `ledger.cpp`, `engine/ps2/mem/heap.cpp` | ported in M1 from commit 38e200b; small tier + TLSF + ledgers; fault handler added |
| doom3-bfg-ps2: `src/ps2/deferred_object.h` | `engine/mem/deferred_object.hpp` | ported in M1 from commit 38e200b |
| doom3-bfg-ps2: `src/ps2/renderer/dma.{h,cpp}`, `dma_list.{h,cpp}`, `pipeline_wait.h` | `engine/ps2/gfx/dma/display_list.*`, `frames.*`, `fence.hpp`, `engine/ps2/gfx/wait.hpp` | ported in M3 from commit abd8c2a: scratchpad list, fromSPR drain, ring restarts, kicks, chain-number fences, before-send present; the drain made a hook for host tests, Ember's encoders in place of the SDK macros |
| doom3-bfg-ps2: `src/ps2/renderer/vif.h` | `engine/ps2/gfx/vif/` | host-safe encoders |
| doom3-bfg-ps2: `src/ps2/renderer/vu.{h,cpp}` | `engine/ps2/gfx/vu/program_manager.*`, `layout.hpp`, `programs.cpp` | ported in M3 from commit 8cd9866: the resident region, the bump-allocated swap region evicted wholesale, the clipper library uploaded with its first caller, the layout checks against the generated headers, the clipper's constants; its prebuilt CALLed MPG chains, rewritten after an idle wait when a program moved, became REF + MPG pieces written into the list per bind (D-59); host-safe over handed-in code spans |
| doom3-bfg-ps2: `src/ps2/renderer/vu1progs/{vu_memory.vush, world.vush, clipper.vusl, clipper.vush, passthrough.vusl, batch_passes.vush, world_lm.vusl}` | `engine/ps2/gfx/vu1progs/{vu_memory.vush, windows.vush, clipper.vus{h,l}, passthrough.vusl, static_lit.vusl}` | ported in M3 from commit 8cd9866: the shared memory map (its lightmap tags, list stats and projector dropped, the canvas mapping added), the output windows, the clipper (its pass selector for the lightmap and projected-light passes dropped: corners keep the real clip w), passthrough; StaticLit's phase 1 and list path (StaticTest's, R3 adding the lighting and the pass kicks) from world_lm and batch_passes, without the index stream and strip path |
| doom3-bfg-ps2: `src/ps2/renderer/vram.{h,cpp}`, `world_textures.cpp` (`TakeRange`, `GiveRange`, `PlanFits`, `Preload`, `MakeResident`, `Evict`, `LinkUses`, `FurthestUse`, `AdvanceBatch`) | `engine/ps2/gfx/vram/allocator.*`, `use_plan.*`, `texture_cache.*` | ported in M3 (R1) from commit a8fb6ee: free ranges (best fit up, first fit down, coalescing) with page alignment added; the per-frame plan, its fit simulations and repack/overflow policy; Belady's furthest next use, its lazy linking split out into `UsePlan`; uploads REF'd through the display list; the materials, sky, streaming, lightmap pages and state-block pool stay doom3's |
| doom3-bfg-ps2: `src/tools/assets/gs_memory.{h,cpp}`, the layout half of `src/tools/assets/gstx_v2.cpp` (`GstxV2Rectangles`, `GstxV2BufferWidth`, `Footprint`, `Place`, `MakeLayout`) | `tools/crates/ember-gs`, `engine/assets/decode/gs_swizzle.{hpp,cpp}` | ported in M4 (A3.1) from commit edcf098: the address tables and `GsMemory` in Rust and C++, the first-fit mip layout without the CLUT (Ember's palettes are renderer objects, D-60), the PSMCT32 rectangles; checked against PCSX2 readback (`GsSwizzle.MatchesTheGs`) |
| doom3-bfg-ps2: `src/ps2/renderer/texture_format.{h,cpp}`, the writer half of `gstx_v2.cpp` | `engine/assets/texture_file.*`, `engine/ps2/gfx/vram/texture_cache.cpp` (the cooked upload), `tools/crates/ember-tex/src/texture.rs` | GSTX v2's idea (a memory image as PSMCT32 rectangles, relocated by one add) carried into `.etex` in A3.3 and written anew: the rectangles carry their page's block and the engine writes their BITBLTBUF, the CLUT is cooked apart, fallbacks are entries of their own (D-69) |
| doom3-bfg-ps2: `src/ps2/system/aio.{h,cpp}` | `engine/sys/fs/async_reader.{hpp,cpp}` | ported in M2 from commit 364372c: slots and tickets, 32 KiB chunks on file boundaries, re-picking per chunk, gathers through a staging buffer, the cached position, release/cancel/drain; shared by both platforms over a native layer, a mutex in place of DI/EI |
| doom3-bfg-ps2: `src/ps2/system/iop_boot.cpp` (`ProbePartition`, `FindOnHdd`, `FindOnUsb`, the no-data report); quake2-ps2: `src/ps2/system/iop_boot.cpp` (dropping a launcher's `pfs0:`) | `engine/ps2/sys/fs/data_root.cpp` | ported in M2 from doom3 commit 364372c and quake2 commit 227a6d3 |
| doom3-bfg-ps2: `src/ps2/system/filesystem.cpp` (`Components`) | `engine/sys/fs/path.cpp` | ported in M2 from commit 364372c: path component rules |
| doom3-bfg-ps2: `src/ps2/debug/log_mirror.cpp` | `engine/sys/fs/log_file.cpp` | ported in M2 from commit 364372c: boot buffer, one open/append/close per line |
| quake2-ps2: `src/ps2/fs/cdvd_device.{h,cpp}` | `engine/sys/fs/disc_reader.{hpp,cpp}`, `engine/ps2/sys/fs/cdvd.{hpp,cpp}` | ported in M2 from commit 1c77d60: the PVD and directory walk, name matching, the bounce buffer and direct reads, the drive bring-up and the `sceCdRead`/`sceCdSync(1)` loop; split into a shared reader over a sector source, the index built in two passes into exact allocations and a `HashMap`, the sync wait bounded |
| quake2-ps2: `src/tools/scripts/make_iso.py` | `scripts/make_iso.py` | ported in M2 from commit 1c77d60: the ISO9660 writer and SYSTEM.CNF; the game-specific file selection dropped for a boot ELF, items and a probe marker; '-' allowed in names; a read-back check |
| quake2-ps2: `src/tools/scripts/make_usb_image.py` | `scripts/make_usb_image.py`, `scripts/image_common.py` | ported in M2 from commit 1c77d60: hdiutil's raw MBR/FAT32 image, payload sizing, the atomic publish; the game-specific staging dropped for a preset's ELFs and a probe marker |
| doom3-bfg-ps2: `src/ps2/system/iop_boot.cpp`, `iop_modules.S` | `engine/sys/boot.cpp`, `engine/ps2/sys/iop/module_manager.cpp` | ported in M2 from commit eb0e004: launch path parsing, IOP reset, loader patches, module starts, fileXio buffer; quake2-ps2's (same author) check of the first load after an unpatched LOADFILE, its resident inventory and free IOP memory probe. The data search and `pfs0:` mount go to `fs` |
| doom3-bfg-ps2: `src/ps2/system/video_mode.h`, `src/ps2/renderer/gs.cpp` (`PaddedRows`, `LayOutBuffers`, `CopyToDisplay`, `WaitVsync`, the GIF/VIF1 claim), `src/ps2/renderer/capture.cpp` (`ReadRows`, `RecoverPipeline`, `ToBgr`); quake2-ps2: `src/ps2/system/video_mode.cpp` (`DtvDisplay`, `ConsoleStandard`) | `engine/ps2/gfx/gs/display_mode.hpp`, `device.{hpp,cpp}`, `pixels.hpp` | ported in M3 from doom3 commit 5850d85 and quake2 commit 227a6d3: page-row padding, the 32/16 column copy, the VBLANK wait, the VRAM readback through VIF1 in bands with its recovery, the 480p DISPLAY with the BIOS offsets (and, from quake2-ps2's experimental_hi-res branch at commit f1f5d4c, 720p's and 1080i's: gsKit's origins, the FRAME field's MAGV, the 1080i SMODE2 write; D-72); libgraph's mode calls and interlaced origins replaced by `SetGsCrt` and pure register computations (ps2sdk `ee/graph/src/graph_mode.c` read for the values), the GS_SET_* macros by Ember's encoders |
| quake2-ps2: `src/ps2/renderer/splash_screen.cpp` | `engine/ps2/renderer/backend.cpp` (`draw_splash`), `tools/crates/ember-tex` (`splash`) | design reference only, no code: a picture drawn before the IOP boots in the first buffer's layout, output on only once it is drawn; the art is baked from a PNG at build time |
| doom3-bfg-ps2: `src/ps2/renderer/dma.cpp` (GPU sampler) | `engine/profile/` | GPU sampler (M5). The frame log is not a port: doom3's kept text rows in RAM and wrote them once, quake2-ps2's formatted and wrote 64-frame dumps on main; Ember's writes binary rows through an Appender (D-54) |
| quake2-ps2: `src/ps2/debug/profile.{h,cpp}`; doom3-bfg-ps2: `src/ps2/renderer/pipeline_wait.h` | `engine/time/`, `engine/profile/` | design reference only, no code: COP0 Count for spans, T2 for wall time, u32 deltas summed into u64 |
| quake2-ps2: `src/ps2/fs/async_io.cpp`, `src/ps2/audio/submit_thread.cpp`, `src/ps2/renderer/hi_res.cpp`; doom3-bfg-ps2: `src/ps2/system/aio.cpp`, `src/ps2/renderer/gs.cpp` (vblank wait) | `engine/sys/thread.hpp`, `engine/ps2/sys/`, `engine/ps2/renderer/backend.cpp` | design reference only, no code: static stacks with `gp = &_gp`, priorities around main, a done semaphore for join, a VBLANK semaphore for the vsync wait |
| quake2-ps2: `src/ps2/debug/stack_trace.{h,cpp}`; doom3-bfg-ps2: `src/ps2/debug/stack_trace.{h,cpp}` | `engine/debug/mips_unwind.{hpp,cpp}`, `engine/debug/callstack.hpp`, `engine/ps2/debug/callstack.cpp` | ported in M2 from quake2 commit 227a6d3 and doom3 commit 30c3e3b: the backward prologue scan, multi-step frames, the delay-slot spill, register-sized frames as undecodable, the always_inline capture, the `#N 0x` log form; made pure over memory images with bounds-checked stack reads, stopping at returns outside the code; new: the frameless-fault walk from `$ra` (`walk_fault`) and the capture's guard against a tail call |
| quake2-ps2: `src/ps2/debug/exception_handler.{h,cpp}`; doom3-bfg-ps2: `src/ps2/debug/crash_report.{h,cpp}` | `engine/debug/crash.hpp`, `engine/ps2/debug/crash_report.cpp`, `engine/assert.cpp` | ported in M2 from quake2 commit 227a6d3 and doom3 commit 30c3e3b: libeedebug's level 1 handlers, the register copy at exception level and the resume on the report's stack, the stages, unwinding from EPC or `$ra`, suspending main, the fatal-error report and its re-entry guard; the report logged line by line through `write_always` with a `crash report end` line |
| quake2-ps2: `src/ps2/debug/scr_print.{h,cpp}`; doom3-bfg-ps2: `src/ps2/debug/scr_print.{h,cpp}` | `engine/debug/screen.hpp`, `engine/ps2/debug/screen.cpp` | ported in M2 from quake2 commit 227a6d3 and doom3 commit 30c3e3b: the private frame buffer, the setup and glyph GIF packets, the hand-driven channel 2, `ResetGraphicsPaths` in GsResetPath order, the DMAC reset, the ROM's TV standard; colours as `Color` |
| quake2-ps2: `src/ps2/debug/pipeline_dump.{h,cpp}`, `src/ps2/renderer/cmd_buffer.cpp` (`ReportPipelineHang`, `DumpChainPosition`, the hang timeout), `src/ps2/renderer/render_system.cpp` (`DumpVuWorkInProgress`) | `engine/debug/gpu.hpp`, `engine/debug/gpu_decode.{hpp,cpp}`, `engine/ps2/debug/gpu.cpp`, `engine/ps2/renderer/backend.cpp` | ported in M2 from commit 227a6d3: the register decodes and what each field means for a stall, the GIF tag read under PSE, GIF packet walking, VIFcode and DMA tag decoding, the chain trail and its last MSCAL, the one-second deadline, VU1 rows 8 to a log write; split into pure decoders tested on both platforms and the hardware reads; VU1 memory read once into a snapshot; the program description from the generated VUSL layout |
| quake2-ps2: `src/tools/scripts/symbolize.py`; doom3-bfg-ps2: `src/tools/scripts/symbolize.py` | `tools/crates/ember-run/src/symbolize.rs` | rewritten in Rust in M2: frames from the log, one batched addr2line with inlining |
| doom3-bfg-ps2: `src/ps2/math/vec_mat.{h,cpp}`, `math.h` | `engine/math/scalar.hpp`, `matrix.cpp`, `engine/ps2/math/vu0.hpp` | ported in M1 from commit 7e4b4c9; trigonometry, floor/ceil, rotations, look_at and the VU0 routines (frustum_cull is new); polynomials after the Cephes Math Library |
| doom3-bfg-ps2: `src/ps2/qwords.h` | `engine/qword.hpp` | ported in M1 from commit 38e200b; `lq`/`sq`/`pcpyld` copies and stores |
| doom3-bfg-ps2: `src/ps2/common.h` (`CountLeadingZeros`, `CountTrailingZeros`) | `engine/bits.hpp` | ported in M1 from commit 38e200b; `plzcw` |
| doom3-bfg-ps2: `src/tools/scripts/run_pcsx2_test.py` | `tools/crates/ember-run` | rewritten in Rust |
| quake2-ps2: `src/ps2/renderer/hi_res.{h,cpp}` | `engine/ps2/gfx/hires/` | beam racing |
| quake2-ps2: `src/ps2/renderer/splash_screen.cpp`, `gamma.h` | `engine/ps2/gfx/gs/` | |
| quake2-ps2: `src/ps2/input/pad.cpp`, `iop_boot.cpp` (`BringUpPadDriver`) | `engine/ps2/sys/input/pads.cpp`, `engine/sys/input/input.cpp` | ported in M2 from commit 1c77d60: the ROM SIO2MAN/PADMAN, closing a launcher's ports, the port state machine (DualShock lock, motor alignment), active-low buttons, stale reads, motors sent on change, the 0.25 rescaled dead zone (`input.cpp`); both ports reported instead of one active pad, `invert_y` |
| quake2-ps2: `src/ps2/input/keyboard.cpp`, `iop_boot.cpp` (`BringUpKeyboardDriver`) | `engine/ps2/sys/input/keyboard.cpp` | ported in M2 from commit 1c77d60: usbd shared with USB storage, no keyboard on a disc boot, raw non-blocking libkbd, the 10 s active / 250 ms idle poll and the loader back-off; HID usages kept as keys (no Quake key table) |
| quake2-ps2: `src/ps2/fs/pkz_pack.cpp` | `engine/assets/package.*` | restartable miniz inflate |
| quake2-ps2: `src/ps2/save/slot_archive.cpp` | `engine/sys/save/slot_archive.{hpp,cpp}`, `engine/sys/save/storage.cpp` | ported in M2 from commit 1c77d60: the CRC-checked header, A/B copies by sequence, the target copy, deleting a half-written copy, the space check; one payload per copy instead of the entry table, sequences compared across their wrap, no fallback past an incompatible newer copy, in-place writes only when asked, asynchronous on a save thread |
| quake2-ps2: `src/ps2/save/memcard.cpp` | `engine/ps2/sys/fs/memory_card.cpp`, `engine/sys/fs/memory_card_tracker.cpp` | ported in M2 from commit 1c77d60: the driver start, `mcGetInfo` and its -1 retry, the IOP open flags, delete-then-create, the bounce buffer, the folder check; both slots, the -2 latch, Error for a card that never settles, `mcSync(1)` polling with deadlines and a lock, as an fs device |
| quake2-ps2: `src/ps2/save/mc_icon.cpp` | `engine/sys/save/icon.{hpp,cpp}` | ported in M2 from commit 1c77d60: icon.sys (Shift-JIS title, lights, colours), the `.icn` layout and the plain square; the MD2 model dropped for an `IconGenerator` the game implements, every value written byte by byte |
| quake2-ps2: `src/ps2/save/drive.cpp` | `engine/sys/save/storage.cpp` (file device) | ported in M2 from commit 1c77d60: slots as files under a save folder, through fs |
| quake2-ps2: `src/ps2/save/miniz_cfg/miniz_export.h`, `working_set.cpp` (deflate flags, tinfl loop) | `engine/compression/` | ported in M2 from commit 1c77d60: the miniz configuration and raw deflate at level 3; a shared wrapper for saves and packages |
| quake2-ps2: `src/ps2/audio/spu_adpcm.h`, `src/tools/host/musenc.cpp` | `engine/assets/decode/adpcm.*`, `tools/crates/ember-audio` | decoder + encoder |
| quake2-ps2 and doom3-bfg-ps2: `.claude/rules/*.md`; PS2Docs: `LESSONS_LEARNED.md` | `.claude/rules/` | rewritten for Ember, with citations |
| oxide-vcl: `samples/hello_triangle/{main.cpp, hello_triangle.vusl}` | `engine/ps2/renderer/backend.cpp`, `engine/ps2/gfx/vu1progs/canvas_triangles.vusl` | ported in M0 (sample), moved into the engine by the game framework; MIT OR Apache-2.0, as the source |
| ps2sdk: `ee/startup/linkfile` | `engine/ps2/linkfile.ld` | ported in M0; stays AFL-2.0 and keeps the ps2sdk notice |
| ps2sdk: `ee/debug/src/font.c` (`msx`) | `engine/ps2/debug/font.cpp` | taken in M2 from commit b452878: the printable ASCII glyphs (0x20-0x7E) of the debug screen font; stays AFL-2.0 and keeps the ps2sdk notice |
| maxsdk (github.com/ps2max32/maxsdk): `examples/bump/{bump.c, mkmat.py}`, `examples/displace/{displace.c, displace.vsm, mkwall.py}` | `samples/bump-cube`, `samples/displace-cube`, `tools/crates/ember-tex` (M3, R4-R6) | design reference only, no code (the repository states no license; D-60): the normal map as 256 k-means palette normals lit on the EE into a CLUT each frame, the three passes (colour, Cd·As, Cs + Cd), the highlight's mirror point and window, displacement on VU1 from heights and gradients, the relief left out by the points. Ember's own lighting differs: the palette's alpha is a relief ratio over the vertex-lit colour pass (D-65) |

**Assets** (CC0, so no notice is required; credited anyway in each sample's `assets/ATTRIBUTION.md`):

| Source | Used in |
|---|---|
| ambientCG (ambientcg.com): Bricks113A, PavingStones138, DiamondPlate008C, the 1K-JPG downloads' `_Color.jpg` and `_NormalGL.jpg`, unmodified (R4); Bricks113A's and PavingStones138's `_Displacement.jpg`, unmodified (R6) | `samples/bump-cube/assets/` and `samples/displace-cube/assets/`, each with its `ATTRIBUTION.md` |

**Fonts** (the license's notice must travel with every copy):

| Source | Used in | License |
|---|---|---|
| Terminus Font 4.49.1 (terminus-font.sourceforge.net), `ter-u16b.bdf` (16-pixel bold), unmodified | `assets/fonts/terminus/`; baked with a shadow into the engine's `DebugFont` (D-62) | SIL OFL 1.1, `assets/fonts/terminus/OFL.TXT`; Reserved Font Name "Terminus Font", so the modified, baked copy is not called Terminus. A shipped product includes `OFL.TXT` |

**Not ported (id-derived or superseded):**
- quake2-ps2's `snd_mix.c` mixer and `audsrv` device: replaced by `ember_audio.irx`.
- Anything in the `src/{client,common,game,server}` trees of quake2-ps2.
- doom3-bfg-ps2's `src/neo/` (id's engine).

## Third-party code

These are vendored as git submodules in `external/`. Each one is pinned to a commit, and its
license is listed in `external/README.md`.

| Library | License | Use |
|---|---|---|
| Dear ImGui | MIT | debug UI |
| glfw | zlib | PC windowing and input |
| miniaudio | MIT-0 / public domain | PC audio |
| miniz | MIT | package and save compression, behind `engine/compression/` (the `ember_miniz` target) |
| volk, Vulkan-Headers | MIT / Apache-2.0 | PC Vulkan loader |
| VulkanMemoryAllocator | MIT | PC GPU memory |
| pl_mpeg | MIT | PC video |
| oxide-vcl | MIT OR Apache-2.0 | VU program compiler (host tool) |
| ps2sdk | AFL-2.0 (+ per-component) | PS2 platform SDK (external install, not vendored) |
