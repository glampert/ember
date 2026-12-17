# Budgets

These are starting targets, re-measured at every milestone gate ([roadmap.md](../roadmap.md)).
Numbers marked "measure" are estimates until hardware runs confirm them. See
[overview.md](overview.md).

## 1. EE RAM (32 MiB)

| Region | Budget | Notes |
|---|---|---|
| ELF code + data (Release) | ≤ 3 MiB | cold code may use `-Os` (decision D-9) |
| Main stack + thread stacks | 256 KiB + 128 KiB | main stack set by `EMBER_MAIN_STACK_SIZE` |
| Core heap (systems, containers, ECS stores) | 4 MiB | small tier + TLSF |
| Display-list rings 2×256 KiB (`kChainRingBytes`, Tag::DisplayList) + frame arenas 2×256 KiB | 1 MiB | the renderer logs the run's peak chain at shutdown; measure it at M5 |
| Streaming heap | 18 MiB | texture EE copies, models, animations, world sections, collision, bank staging; video borrows from it |
| IO staging + audio EE side | 384 KiB | AsyncReader buffers, audio command ring, status block |
| Debug/ImGui arena | 1.5 MiB | Debug/Profile only; excluded from the shipping budget |
| Headroom | ~3 MiB | |
| **Total** | **~32 MiB** | |

Gate rule: after unloading a level, every `mem::Tag` ledger returns to its baseline.

## 2. VRAM (4 MiB = 512 pages of 8 KiB)

See the profile table in [rendering.md §1.6](rendering.md#16-display-modes-and-vram-profiles).
The engine's default is NTSC 640×448 **32/32** with Z16S (`renderer::DisplayConfig`), leaving
1,327,104 B (162 pages) for textures, CLUTs and font atlases. A game that needs more picks 32/16
(1,900,544 B) in its `game::Config::display`.
- The top `max_palettes` × 4 blocks are CLUT slots (32 × 1 KiB, 4 pages, by default); the rest is
  the texture cache's arena (158 pages at 32/32), which holds what a frame draws with and repacks
  or evicts mid-frame when a frame needs more (rendering.md §1.5).

## 3. VU1 memory

- Data memory is 1024 qwords; micro memory is 16 KiB (2048 instructions).
- The data layout lives in `vu_memory.vush` and each program's generated header
  ([rendering.md §1.4](rendering.md#14-vu1-programs-and-the-program-manager)).
- Micro memory as of M3 (the init log): resident 42 instructions (Passthrough, CanvasTriangles),
  a swap region of 1422 (StaticLit takes 459), the clipper library 579 at 1464. The clipper's
  address moves down if it grows; the swap region pays for it.
- A double-buffer half is 306 qwords: CanvasTriangles takes 75 vertices a batch (3 + 4n qwords
  with its packet); StaticLit 63 (21 triangles): its 43-qword draw header, then 1 + 4n qwords in
  one UNPACK of at most 256. The header is sent again with every batch of a draw: 688 bytes a
  batch, about 17% of a full one.
- Batch limits that follow from it, measured in doom3-bfg-ps2: 88 unique vertices for 3-qword
  layouts, 68 for 4-qword layouts, and 40 for skinned batches with a 24-joint palette.

## 4. IOP (2 MiB) and SPU2 (2 MiB)

- **IOP:** SDK modules plus `ember_audio`, with its stream buffers sized at init. Measured at
  milestone M7.
- **SPU2:** system area, reverb work areas (optional), 4 stream rings (2 halves each), and the
  bank heap (the rest), as in [audio-video.md §1.4](audio-video.md#14-iop-side-engineps2iop_modulesember_audio).

## 5. Frame time

**60 Hz NTSC = 16.67 ms per frame; 50 Hz PAL = 20 ms.**

| Stage (EE main thread) | ms |
|---|---|
| Input, audio update, streaming bookkeeping | 1.0 |
| Gameplay + physics | 4.0 |
| Animation (joint matrices, VU0) | 1.5 |
| Visibility, cull, sort, texture plan | 2.5 |
| Display-list build | 4.0 |
| Slack | 3.6 |
| **Total** | **16.6** |

| Stage (parallel, previous frame) | ms |
|---|---|
| VU1 + GS | ≤ 15 |

How the budgets are measured:
- **EE stages:** frame log markers on hardware.
- **VU1 and GS:** the GPU sampler; VU cycle estimates come from oxide-vcl's cycle model.

doom3-bfg-ps2 targets 30 fps with far heavier content. Ember's 60 fps target is held by
content budgets: the cooker warns when a level section goes over its batch, vertex or texture
budget.
