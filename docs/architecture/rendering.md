# Rendering

Rendering is split into two modules:

- **`gfx`**: low-level graphics for each platform, PS2 (`gs`, `dma`, `vif`, `vu`, `vram`,
  `hires`) and PC (`vk`). It has no common public API; only `renderer` calls it.
- **`renderer`**: the high-level layer, which deals in views, models, meshes, materials,
  textures and world geometry. It has its own platform backend that calls into `gfx`.

The design follows doom3-bfg-ps2's rendering architecture (`docs/plans/RENDERING_ARCHITECTURE.md`
in that repo) and Renderware's Sky2 pipelines. See [overview.md](overview.md) for the frame
timeline and [budgets.md](budgets.md) for VRAM and VU1 budgets.

## 1. PS2 low-level graphics (`ember::gfx`)

| Namespace / folder | Responsibility | Ported from |
|---|---|---|
| `gfx::gs` `ps2/gfx/gs/` | GS init/restart, display modes, contexts, register encoders, vsync/flip, capture | doom3-bfg-ps2 `gs.cpp`, `video_mode.h`; quake2-ps2 `gs.cpp`, `splash_screen.cpp`, `gamma.h` |
| `gfx::dma` `ps2/gfx/dma/` | scratchpad `DisplayList`, `ChainRing`, fences, pipelined kick | doom3-bfg-ps2 `dma.h`, `dma_list.*`, `pipeline_wait.h` |
| `gfx::vif` `ps2/gfx/vif/` | constexpr VIFcode encoders, host-safe (shared with tools and tests) | doom3-bfg-ps2 `vif.h` |
| `gfx::vu` `ps2/gfx/vu/` | `ProgramManager` (resident region, swap region, clipper library), frame constants, VUSL programs (`ps2/gfx/vu1progs/`), layouts | doom3-bfg-ps2 `vu.*`, `vu1progs/` |
| `gfx::vram` `ps2/gfx/vram/` | page/block allocator, texture cache with a per-pass plan and Belady eviction | doom3-bfg-ps2 `vram.*`, `world_textures.*` |
| `gfx::hires` `ps2/gfx/hires/` | 720p/1080i beam-racing strip presenter | quake2-ps2 `hi_res.*` |

### 1.1 GS device and display modes

```cpp
namespace ember::gfx::gs {                    // engine/ps2/gfx/gs/
enum class Standard : u8 { Auto, Ntsc, Pal };           // Auto: the console's ROM region
enum class Output : u8 { Interlaced, Progressive480, Progressive720, Interlaced1080 };  // HD: D-72
enum class Interlace : u8 { Field, Frame };
enum class FrameFormat : u8 { Color16, Color32Display16, Color32 };   // draw/display bits
enum class DepthFormat : u8 { Depth16, Depth32, None };   // 16 → PSMZ16/PSMZ16S (matched to the colour group), 32 → PSMZ32
struct DisplayMode { Output output; Standard standard; Interlace interlace;
                     FrameFormat frame_format; DepthFormat depth_format; };   // display_width(): 640, 1280, 1920
struct VramLayout;                            // pages of the draw/display/depth buffers, texture blocks

// display_mode.hpp: pure, host-tested
const char* validate(const DisplayMode&);     // why the GS cannot run it, or nullptr
VramLayout plan_layout(const DisplayMode&);   // whole page rows, page-aligned from 0
DisplayTiming display_timing(const DisplayMode&, s32 bios_dx, s32 bios_dy);  // DISPLAY1/2, PMODE
DisplayBuffers display_buffers(const DisplayMode&, u32 page, Psm);           // DISPFB1/2
// HD (D-72): 720p is two 1280x720 PSMCT16 buffers, 1080i two 1920x512 FRAME-mode fields (each
// the whole buffer: 1024 of its 1080 lines), 480 of 512 pages each, so both run 16/16 with
// DepthFormat::None (validate refuses depth, 32-bit colour and FIELD mode there). SetGsCrt 0x52
// and 0x51; DISPLAY from gsKit's console-set origins (720p 306/24 over 1280 clocks and 720 lines,
// 1080i 236/38 over 1920 and 1080), the board's offsets, the magnification that fits, centred;
// 1080i keeps an even start, a FRAME field's MAGV one less, and SMODE2 (1, 1, 0) written after
// SetGsCrt, which leaves FFMD at FIELD (quake2-ps2's experimental_hi-res branch, run on a
// console).

enum class PresentMode : u8 { Pipelined, Immediate };
enum class Target : u8 { Draw, Displayed };

class Device {                                // device.hpp (PS2)
public:
    bool init(const DisplayMode& mode, Color background);  // output on only after VRAM is cleared
    bool restart(const DisplayMode& mode);    // between frames only: full GS reset, textures evicted (EE copies kept)
    void write_frame_state(GifWriter&, Target) const;      // FRAME, ZBUF, XYOFFSET, SCISSOR, TEST, ALPHA, dither
    void write_clear(GifWriter&, Color) const;
    void upload_image(std::span<const Qword>, u32 block, u32 width_64, Psm, u32 w, u32 h);
    void wait_vsync();                        // sleeps on the VBLANK semaphore
    void begin_frame();                       // a pipelined flip applied first
    void present(PresentMode mode);           // Pipelined | Immediate (32/16: always Immediate)
    bool capture(Target, std::span<u8> rgb);  // VRAM readback (VIF1 + MSKPATH3 + FINISH + BUSDIR)
    const VramLayout& layout() const;
};

// Register encoders (registers.hpp), host-safe constexpr: every field masked, and a value that
// does not fit is a Debug assert. They replace ps2sdk macros with known bugs (unparenthesized
// arguments in VU_GS_PRIM/VU_GS_GIFTAG, signed entries masked in GS_SET_DIMX). TEST always sets ZTE.
constexpr u64 prim(const Prim&);              // designated initializers: { .type = Sprite, .textured = true }
constexpr u64 tex0(const Tex0&);  constexpr u64 tex1(const Tex1&);  constexpr u64 test(const Test&);
constexpr u64 frame(u32 page, u32 width_64, Psm psm, u32 mask);
constexpr u64 zbuf(u32 page, Psm psm, bool mask);
constexpr u64 dimx(const s8 (&matrix)[4][4]);
constexpr u64 display(u32 dx, u32 dy, u32 mag_h, u32 mag_v, u32 width_vck, u32 height_lines);
// ... rgbaq, xyz, uv, st, xyoffset, scissor, alpha, clamp, bitbltbuf, trxpos/reg/dir, pmode, dispfb, ...

// gif.hpp
struct GifTag { u64 lo, hi; };
constexpr GifTag gif_tag(u32 nloop, bool eop, GifFlag flag, GifRegList regs);   // gif_regs(Rgbaq, Xyz2)
constexpr GifTag gif_tag_with_prim(u32 nloop, bool eop, GifFlag, GifRegList, u64 prim);
class GifWriter;   // PACKED A+D and IMAGE tags over a span; finish() sets EOP on the last tag only
} // namespace ember::gfx::gs
```

Ember links none of ps2sdk's libgraph, libdraw, packet2 or libdma (D-55): the encoders above, the
VIF encoders (§1.3), DMA tags, the display list (§1.2), a `ChainBuilder` for one-shot chains
outside frames, and `dma::send_normal`/`send_chain`/`wait` (the `Dn_` registers written directly)
cover what they did. `ember-lint`'s `gfx-sdk` rule rejects their headers.

Display modes:
- **NTSC 640×448** and **PAL 640×512**: interlaced, FIELD mode, full-height buffer, flicker
  filter on. **FRAME** mode draws a half-height buffer shown on both fields and has no flicker
  filter; it is the fill-rate fallback. The canvas keeps display coordinates; the VU mapping
  halves y.
  - libgraph's origins: NTSC 652/26, PAL 680/37 over a 2560-clock line, the origin doubled less a
    line in FIELD mode; MAGH 4x (register 3).
  - The flicker filter (libgraph's `graph_set_framebuffer_filtered`): both read circuits on one
    buffer, circuit 2 a line down (`DISPFB2.DBY` 1, DISPLAY2 one line shorter), circuit 1 merged
    over it at a constant alpha of 0x70 (`PMODE.MMOD` 1). Both DISPFBs move on every flip.
- **480p**: `SetGsCrt(0, 0x50, 1)` in FRAME mode, filter off. DISPLAY1/2 are written directly:
  gsKit's 232/35 origin over 1440 clocks and 480 lines, the magnification that fits (2 clocks a
  pixel, `DISPLAY.magH` register 1), centred, plus the BIOS's `_GetGsDxDyOffset`. `--video 480p`
  sets FRAME mode; 480p in FIELD mode is refused.
- **720p and 1080i**: see §1.6. 1080i needs `SMODE2 = (1, 1, 0)` after `SetGsCrt`.
- Ember calls `SetGsCrt` and writes the display registers itself (`gs::Device::init`): no libgraph,
  whose `graph_initialize` always uses the console's own region. `Standard::Auto` reads the ROM's.

Framebuffer formats:

| `FrameFormat` | Buffers | Use |
|---|---|---|
| `Color32` (32/32) | two `PSMCT32` + depth | the default (`renderer::DisplayConfig`, with `Depth16`, i.e. `PSMZ16S`): best quality; 8-bit destination alpha |
| `Color32Display16` (32/16) | one `PSMCT32` draw buffer + one `PSMCT16S` display buffer, copied during vblank as dithered 64-pixel columns | 32-bit blending with 16-bit VRAM cost, when 32/32 leaves too little texture VRAM |
| `Color16` (16/16) | two `PSMCT16` + depth | most texture VRAM; 1-bit alpha; dithering (`DIMX` packed by hand) |

Depth formats:
- Depth must belong to the colour buffer's format group. `PSMZ16S` pairs with 32-bit colour,
  `PSMZ16` with `PSMCT16`, and `PSMZ32` only with 32-bit colour. `init` rejects any other
  combination.
- `ZTEST` is `GREATER_EQUAL` and the near plane maps to the maximum depth value. `TEST.ZTE`
  must be 1.

Mode changes:
- They go through `renderer::set_display_mode()` and take effect at the next frame boundary
  with a full `gs::Device::restart()`.
- The engine never re-lays out buffers under a running GS. PCSX2's hardware renderer returned
  stale render targets when doom3-bfg-ps2 tried that.
- Textures leave VRAM and upload again on their next use; their EE copies stay resident.

vsync and present:
- An `INTC_VBLANK_S` handler signals a semaphore, and `wait_vsync()` sleeps on it (a 100 ms
  watchdog in Debug; a CSR VSINT poll if the handler cannot be installed).
- 32/32 and 16/16 flip at the next vsync of either field: Immediate waits and repoints both
  DISPFBs; Pipelined leaves the flip to the VBLANK handler, and `begin_frame` waits for it before
  anything draws into the old front buffer.
- 32/16 copies its PSMCT32 draw buffer into the PSMCT16S display buffer after the vsync: textured
  sprites in 64-pixel columns, dithered, UVs half a texel in (doom3-bfg-ps2's `CopyToDisplay`).
  It needs a DMA kick, never made from the handler, so it presents as Immediate in both modes.
  Whether the copy fits in vblank is a console measurement.
- `init` claims VIF1 and the GIF (`gfx::reset_paths`, shared with the debug screen), masks every
  GS event (waits poll CSR), keeps the output off while it clears every buffer to the background
  colour, then turns it on: whatever VRAM held never scans out. `shutdown` restores the IMR.

The boot splash (D-56):
- `game::run` starts the window and renderer before the IOP boots, and `Backend::init` draws the
  splash into the buffer on screen in that mode's exact layout: a 512×192 PSMT8 texture and its
  CSM1 CLUT uploaded to texture VRAM, drawn point-sampled and centred (half height in FRAME
  mode). It stays through the IOP reset, the drivers and `Game::init`; the first present
  replaces it. `game::Config::splash_min_ms` (or `--splash-ms`) holds it longer.
- The image is baked at build time by `ember-tex splash` (`tools/crates/ember-tex`, run by `ember_add_splash_image` in
  `cmake/EmberSplash.cmake`); `game::Config::splash` names a game's own, nullptr is Ember's logo
  (`docs/images/ember-engine-logo.png`). The PC draws the same data the same way (§1.8, D-57).

VRAM capture (`Device::capture`, ported from doom3-bfg-ps2's `capture.cpp`):
- In 64-row bands: a VIF1 packet of MSKPATH3, FLUSHA and a DIRECT of BITBLTBUF, TRXPOS, TRXREG,
  FINISH and `TRXDIR` 1; wait for the DMA, CSR.FINISH and an empty VIF1 FIFO; set
  `VIF1_STAT.FDR` and `BUSDIR`; receive the band by VIF1 DMA into 64-byte lines (written back
  before, invalidated after); turn both back and unmask PATH3. Every step has a half-second
  deadline, after which the paths are reset, the registers restored and the capture fails.
- `renderer::Renderer::request_capture` copies the next frame (the PC copies its render target,
  so a capture is the drawing size whatever the window's: §1.8); `renderer::write_png` writes it. `--capture N,M` writes
  `user/captures/capture-N.png` (`renderer::write_capture`), `--capture-splash` the splash. Captures prove the buffer's contents, not
  DISPLAY's position or magnification.

### 1.2 Display list and pipelined frames

```cpp
namespace ember::gfx::dma {                   // engine/ps2/gfx/dma/
struct ChainRing { std::span<Qword> qwords; };   // main RAM, 64-byte aligned
struct DrainHook;    // moves a filled scratchpad half into the ring (PS2: fromSPR DMA; tests: memcpy)

class DisplayList {  // display_list.hpp: host-safe
public:
    void begin(ChainRing& ring);
    std::span<Qword> cnt(u32 qwords, u32 vif0, u32 vif1);       // payload follows the tag
    gs::GifWriter begin_direct(u32 max_qwords);                 // GIF data over PATH2
    void end_direct(gs::GifWriter& writer);                     // EOP on its last tag
    void flush(); void flush_e(); void flush_a(); void mscal(u32 instruction);
    std::span<Qword> unpack(vif::UnpackFormat format, u32 vectors, u32 address, u32 vif0 = vif::kNop);
    void ref(const void* data, u32 qwords, u32 vif0, u32 vif1); // kept unchanged until its fence
    void mpg_upload(u32 address, std::span<const Qword> code);
    const Qword* close();                                       // FLUSH, FINISH, END; drained
};

using Fence = u32;   // fence.hpp: chains numbered from 1 as they are kicked
class Frames {       // frames.hpp, PS2: the list over the scratchpad, two rings, kicks, waits
public:
    bool init(u32 ring_bytes);                 // two rings in Tag::DisplayList
    void begin_frame();                        // the other ring
    DisplayList& list();
    void kick();                               // wait for the chain in flight, run the
                                               // before-send action, send this chain on VIF1
    void wait_idle();
    void set_before_send(void (*action)(void*), void* user);
    Fence open_fence() const; bool fence_done(Fence fence) const;
};
}
```

**The display list lives in the scratchpad.** Every DMA tag and VIF/GIF payload is written into
one of two 8 KiB halves of the 16 KiB scratchpad. A full half drains to the main-RAM `ChainRing`
by `fromSPR` DMA (channel 8) while the EE fills the other half.
- The EE never writes the ring through the cache, so no `SyncDCache` is needed per kick
  (`dma::send_chain_from_ring`); the rings are written back once when they are allocated.
- Per-frame data (the screen mapping, canvas batches; later joint palettes, light blocks, particle
  emitters) is written into CNT payload with `unpack`, never into cached main memory. Data that
  stays in EE memory (microprograms, cooked batches, texture pixels) is REF'd, written back by its
  owner and kept unchanged until its chain's fence is done.
- The chain uses CNT, REF and END tags, so it is position-independent. Every reservation leaves
  room for the 4-qword terminator.
- A ring that cannot hold the next command calls the restart hook: `Frames` kicks the chain built
  so far, waits for it and restarts the ring at offset 0. That is a "ring restart", counted per
  frame and logged once per run: it stops the EE for a whole chain on a console, so rings are sized
  from measured peaks (budgets.md). The renderer logs the run's peak chain at shutdown.
- The drain is a hook, so the whole list (reservations, halves, restarts, the chain's shape) runs
  in the unit tests on both platforms with a `memcpy`; on PS2 a test builds the same frames
  through the real scratchpad and compares the rings.

**Pipelining** (D-58). Two rings: the EE builds frame N+1 while VIF1, VU1 and the GS draw frame N.
- `gs::Device::finish_drawing()` ends frame N's build: the next frame draws into the other buffer.
- Frame N+1's `kick()` waits for N's chain (VIF1's DMA, then its FINISH), runs the before-send
  action (`Device::show`: wait for the next vsync, flip to N; 32/16 copies into its display
  buffer), and only then sends N+1, which draws into the buffer that flip took off the screen.
- `renderer::Config::pipelined_frames = false` (`--serial-frames`) waits for each chain and shows
  it at once, as a frame with a capture, a display restart and shutdown do (`drain_frames`).
- Fences are chain numbers: `open_fence()` is the number the chain being built gets,
  `fence_done(f)` is true once a later chain was kicked or that chain was waited for.
- Frame log counters (Debug and Profile): `dl kicks`, `dl spr drains`, `dl ring restarts`,
  `dl chain bytes`, `dl gpu wait us`; profiler scopes `dl kick` and `dl drain`.

**Ordering rules** (VIF1 decodes a DIRECT block as soon as it arrives, so a DIRECT is *not*
ordered against geometry the previous batch has yet to XGKICK):
- Per-batch GS state rides in the VU output packet, where XGKICK orders it.
- Texture uploads are preceded by `FLUSHA`.
- A bare `DIRECT` state block is used only at frame start or after an explicit `FLUSH`.
- In a multi-tag XGKICK, only the last GIF tag may set EOP.
- SCISSOR does not clip image uploads.

**Hang detection.** Every wait goes through `gfx::wait_until` (D-52): with
`EMBER_ENABLE_GPU_DUMP` it gives up after a second and dumps the path. Each kick points the dump
at the chain it sent (read through the uncached mirror), so the trail walks the real chain to
`D1_TADR`.

### 1.3 VIF encoders

```cpp
namespace ember::gfx::vif {                   // engine/ps2/gfx/vif/vif.hpp
enum class UnpackFormat : u8 { S32 = 0x0, S16 = 0x1, S8 = 0x2, V2_32 = 0x4, V2_16 = 0x5, V2_8 = 0x6,
                               V3_32 = 0x8, V3_16 = 0x9, V3_8 = 0xA, V4_32 = 0xC, V4_16 = 0xD,
                               V4_8 = 0xE, V4_5 = 0xF };
constexpr u32 unpack(UnpackFormat format, u32 count, u32 address,
                     UnpackAddress mode = Absolute, UnpackExtend extend = Sign);   // count 1-256
constexpr u32 stcycl(u32 cycle, u32 write);
constexpr u32 base(u32 qwords);
constexpr u32 offset(u32 qwords);
constexpr u32 itop(u32 value);
constexpr u32 mscal(u32 instruction);
constexpr u32 mpg(u32 instructions, u32 address);   // 1-256
constexpr u32 direct(u32 qwords);                   // 1-65536
constexpr u32 mskpath3(bool mask);
constexpr u32 kNop = 0x00000000, kFlushE = 0x10000000, kFlush = 0x11000000, kFlushA = 0x13000000;
}
namespace ember::gfx::dma {                   // engine/ps2/gfx/dma/: tag.hpp, chain.hpp, channel.hpp
constexpr Tag cnt(u32 qwords, u32 vif0, u32 vif1);  // and ref, refe, refs, next, call, ret, end
class ChainBuilder;                           // one-shot chains outside frames (gs::Device): open_cnt/open_direct/append/close_cnt, ref, mpg_upload, end
void send_normal(Channel, std::span<const Qword>);  void send_chain(Channel, std::span<const Qword>);
void wait(Channel, const char* what);         // a stall dump after a second (D-52)
}
```

Counts the hardware encodes as 0 for their largest value (256 instructions, 65536 qwords, 256
vectors) take the real value. Every field is masked and an out-of-range value is a Debug assert.
The encoders are host-safe. The Rust cooker (`ember-vif`) produces the same packets, and host
tests decode cooked packets with the C++ decoder.

### 1.4 VU1 programs and the program manager

```cpp
namespace ember::gfx::vu {
enum class Program : u8 { Passthrough, CanvasTriangles, StaticLit, Displace, Count }; // grows per pipeline
enum class Residency : u8 { Resident, Swappable };
struct ProgramCode { const char* name; std::span<const Qword> code; Residency residency; bool calls_clipper; };
class ProgramManager {
public:
    bool init(std::span<const ProgramCode> programs, const ProgramCode& clipper, u32 clipper_address);
    u32 bind(dma::DisplayList& list, Program program); // writes the uploads it needs; returns the entry
    void invalidate();                                 // after anything else touched micro memory
};
// frame_constants.hpp: FrameConstants, init_frame_constants, set_view_projection,
// set_canvas_mapping, write_frame_constants (once a frame), write_view_projection (mid-frame)
} // programs.hpp (PS2): init_programs(manager), viewport(device), the batch layouts
```

**Programs.** Written in VUSL in `engine/ps2/gfx/vu1progs/` and compiled by oxide-vusl
([build.md §3](build.md#3-custom-build-steps)). The generated header holds the VU memory layout,
and `programs.cpp` `static_assert`s every program's against `layout.hpp`, so a layout mismatch
fails the build instead of rendering garbage. `engine/ps2/gfx/vu/program_code.hpp` defines
`VUSL_DECLARE_PROGRAM`, which each generated header expands into `vusl::<name>::code()`: the code
as whole qwords, so nothing else names the link symbols.

| Program | Residency | Instructions | What it does |
|---|---|---|---|
| `Passthrough` | resident | 5 | kicks the GIF packet at XTOP, then the null tag |
| `CanvasTriangles` | resident | 36 | `renderer::Canvas` triangles: maps pixels with the frame's canvas mapping, kicks its packet from its own half, then the null tag; 75 vertices a batch |
| `StaticLit` | swappable | 459 | a static mesh's batch (R3, D-63): transformed, lit per vertex (renderer/lighting.hpp) and projected once, each triangle sent, rejected or clipped, every output window kicked once per material pass behind that pass's A+D block |
| `Displace` | swappable | 657 | a displaced surface's patch (R6, D-66): its points moved out along the normal, their normals rebuilt from their gradients, lit and projected a row at a time, sent as triangle strips (ADC restarts) or as triangles judged and clipped, every window kicked once per pass |
| `Clipper` (library) | at 1464 | 579 | `clip_triangle`: near plane and guard band, a fan into the window |

**Micro memory** (2048 instructions; D-59):
- Resident programs are placed from 0 at init and never evicted; the clipper library sits at its
  `#pragma library` address at the top, and programs call it with `jalr`.
- Swappable programs are bump-allocated between them and evicted wholesale when the next one does
  not fit.
- `bind` writes the uploads a program needs into the frame's display list: the clipper's first
  when the program calls it and it is absent, then the program's, as REF + MPG pieces of 256
  instructions at its current address. Nothing is prebuilt or rewritten, so a swap never waits for
  the GPU; chains run in order, so the residency tracked while building a chain is what micro
  memory holds when VIF1 runs it, pipelined frames and ring restarts included. A device restart,
  and anything that uploads behind the manager's back, calls `invalidate`.
- The init log gives the layout: `VU1 programs: 4, resident 42 instructions, swap region 1422,
  clipper 580 at 1464`. StaticLit and Displace fit the swap region together (1116 of 1422,
  asserted in `programs.cpp`), so a frame of both uploads each once.

**Data memory** (1024 qwords; the layout lives in `vu_memory.vush`, the EE's side in
`layout.hpp`):

```
qw 0..15     frame constants (12 used): view-projection, GS scale/offset with the clipper's shrink
             and distance, clip scale, the output window state, the null tag, StaticLit's
             window tag (PACKED ST, RGBAQ, XYZ2, no PRIM), the canvas mapping
qw 16..39    the running program's work area (spills; kept by no program across another)
qw 40..651   double-buffered input (BASE 40, OFFSET 306) → XTOP
qw 652..953  two output windows (a tag + 50 vertices of ST, RGBAQ, XYZ2), alternated across batches
qw 954..956  scratch
qw 957..1023 the clipper's ping-pong buffers, saved registers and spills
```
- `write_frame_constants` sends the block after a FLUSHE, with VIF1's BASE and OFFSET, and resets
  the window state: once a frame, before any program runs. `write_view_projection` updates only the
  matrix and the GS mapping mid-frame. The canvas mapping lives in the frame constants, not the work
  area, so a 3D program's spills cannot clobber it between canvas batches.
- Batches are unpacked at TOPS (`UnpackAddress::AddTops`) and run with no FLUSH between them: VIF1
  fills one half while VU1 runs the other. Every program that kicks from its input half kicks the
  null tag last (vu-microprograms.md).
- Size a batch by its *last* write. An overrun into the other half of the double buffer hangs
  a real console while PCSX2 shows nothing.

**StaticLit** (R3, D-63; `vu1progs/static_lit.vusl`, the EE's side in `vu/static_lit.hpp`):
- A static mesh is expanded once, at `create_static_mesh`, into batches of whole triangles in EE
  RAM: each its count qword and up to 63 vertices of four qwords (position, normal, colour, ST),
  one UNPACK. Frames REF them; nothing is copied per frame.
- Each draw writes a 49-qword header into the chain for every one of its batches, unpacked at the
  half's start: the model-view-projection (the model matrix times the frame's guard-band
  view-projection, on the EE), the lights in the draw's model space (`renderer::to_model_space`),
  the material's colour scale, the pass count, and one A+D block a pass (TEX0 with CLD=1 for an
  indexed texture, TEX1, MIPTBP1, MIPTBP2, CLAMP, ALPHA, TEST, ZBUF, PRIM: nine registers since
  A3.2's mips, PRIM at `kStaticLitPassPrim`, which Displace rewrites per patch). The batch follows as a REF'd UNPACK
  behind it, then MSCAL. Per-draw data rides with the batch, so nothing waits for VU1 between
  draws (no FLUSHE) and the work area stays the program's.
- Phase 1 lights each vertex with `renderer/lighting.hpp`'s formula into its PACKED RGBAQ; phase 2
  is the list path above. A window that closes is kicked once per pass, each time behind that
  pass's A+D block: the batch is transformed, lit and clipped once whatever the pass count (D-60).
- The first pass writes depth; later passes test GEQUAL with ZBUF's mask set, so they land on the
  first pass's pixels only (gs-renderer.md: coplanar overlays).
- A draw's textures are planned in pass order and bound before its batches, each pinned while the
  next binds (`TextureCache::bind`'s `also_pinned`), so a material's colour map is never evicted
  for its normal map mid-draw.

**Displace** (R6, D-66; `vu1progs/displace.vusl`, the EE's side in `vu/displace.hpp`):
- A displaced surface (renderer/displacement_image.hpp) is 8 x 8 patches; at a level of L quads a
  patch side a patch is (L + 1)² baked points (height, gradient along u, gradient along v; V4_16,
  read with itof15), its edge points repeated so it is one REF. Nothing is built per surface or
  copied per frame: the frames REF the image's arrays where they were linked.
- Each patch's batch is a 53-qword head unpacked at the half's start (StaticLit's draw header,
  `lit_draw.vush`; the surface's shape: the displacement, the slopes, the steps in model space and
  ST; the patch: its first point, side, count and how it is sent), then the points REF'd behind it
  with an UNPACK V4_16 (a patch's padding point reads as two VIF NOPs), then MSCAL. The head is
  written into the chain with every patch, as StaticLit's is (D-63): 848 bytes a patch, so a frame of
  three faces at level 8 (192 patches) builds 140-190 KiB of chain.
- The EE judges each patch on its bounds (the quad and the quad moved out to height 1, in clip
  space with the frame's guard band scale): wholly outside one plane, culled; wholly inside the
  band, strips; else triangles.
- The program walks the patch a row at a time: the row's points displaced and normalized into a
  ring of two rows of `Projected` after the points (a loop of 13 cycles a point), then lit and
  projected in place (StaticLit's phase 1, 93 a point, pipelined). Two loops, because the lights'
  and the displacement's vectors together do not fit VU1's registers (one loop fell back to
  oxide-vcl's unscheduled mode). The last write is the second row: 53 + 81 + 72 = 206 of the half's
  306 qwords at level 8 (asserted).
- A strip patch sends each row of quads as one strip, top and bottom points alternating, its first
  two vertices with ADC set (XYZ3: no drawing kick), so the next strip starts in the same packet;
  the passes' PRIM is TRISTRIP, LINESTRIP in wire mode. A row's 2(L + 1) vertices go in whole, two
  rows of level 8 to a window. A triangle patch walks the same strip as triangles, each the corner
  and the two before it (the strip's diagonal), sent, rejected or clipped as StaticLit's are; the EE
  writes its passes' PRIM as TRIANGLE so the clipper's fans draw.

**Clipping.**
- The screen maps to ±(width/4096, height/4096) of clip space, so the GS's 4096-pixel window
  acts as a guard band. The picture is centred at X = 2048. `set_view_projection` applies that
  scale to the columns of `math`'s `perspective()` result, which knows no screen size (D-39); the
  frame's clip scale (1/0.8, `kGuardBandScale`) then judges corners against 0.8 of the window, the
  reach of 12.4 coordinates.
- A batch with every vertex inside the band takes the fast strip path (M4's cooked Static;
  StaticLit walks every batch as triangles).
- Otherwise each triangle tests its vertices' clip flags: OR = 0 means emit as is, AND ≠ 0
  means reject, and anything else goes to the Sutherland-Hodgman clipper (near plane and band).
  In doom3-bfg-ps2, 92% of clipper calls used to emit nothing before this flag test.
- Add `1e-20` to clip w so a w of 0 does not lose UVs.
- A program that kicks its own input must kick a null tag second.

### 1.5 VRAM and the texture cache

```cpp
namespace ember::gfx::vram {                    // engine/ps2/gfx/vram/, host-safe
enum class Granularity : u8 { Block, Page };     // 256 B / 8 KiB
class Allocator {                                // free ranges of blocks
public:
    bool take(u32 blocks, Granularity granularity, bool from_top, u32& out_block);
    void give(u32 block, u32 blocks);
};
class UsePlan {                                  // a frame's uses in draw order, next uses
public:
    bool add(u32 texture);
    void advance();
    u32 next_use(u32 texture);                   // linked lazily, the first time a frame asks
};
struct TextureImage { std::span<const Qword> pixels; std::span<const assets::TextureRect> rects;  // rects: cooked
                      gs::Psm psm; u32 width, height, buffer_width, footprint; };
class TextureCache {                             // EE RAM is the home; VRAM is a per-frame staging area
public:
    void reset(u32 begin_block, u32 end_block);  // init and every mode restart: nothing resident
    void add(u32 texture, const TextureImage& image);
    void begin_frame();
    void plan_use(u32 texture);                  // the frame's textures, in draw order
    void commit(dma::DisplayList& list);         // before any draw: uploads, evictions, a repack
    Placement bind(dma::DisplayList& list, u32 texture); // each draw, in the planned order
    const CacheStats& stats() const;
};
}
// gs/texture_layout.hpp: texture_footprint_blocks (from the far corner), texture_buffer_width (TBW)
```

Textures stay resident in EE RAM (the game's pixels, borrowed: D-61). VRAM holds what the frame
draws with, between the frame buffers and the CLUT slots.

**Per-frame plan.** Each frame first plans its textures in draw order, then `commit` makes them
resident:
1. Textures that are already resident stay where they are.
2. If the missing ones will not fit as things stand, every texture the frame does not plan leaves.
3. If they still cannot be placed around the ones staying, the arena empties and takes the plan in
   order. This is counted as a repack.
4. If the plan does not fit even in an empty arena (an overflow), the missing textures come in as
   their draws do: `bind` evicts the texture whose next use is furthest away (Belady's choice, from
   `UsePlan`), never the current draw's.

This is safe because the GS runs the chain in order and every upload is preceded by `FLUSHA`. A
texture larger than the arena draws untextured, counted as a fallback.

**Uploads** are written into the frame's list: `FLUSHA`, a CNT with DIRECT carrying the transfer's
A+D setup (BITBLTBUF, TRXPOS, TRXREG, TRXDIR) and the first IMAGE tag, then the pixels REF'd from
EE memory by DIRECT in chunks of up to 32767 qwords (an IMAGE tag's NLOOP), the last tag ending the
packet; a TEXFLUSH after each burst. A texture of a page or more is placed on a page, a smaller one
on any block; its size is the far-corner block (`texture_footprint_blocks`).

**Cooked textures** (M4 A3, D-69: `.etex`, `Renderer::create_cooked_texture`). The asset's EE copy
is its whole GS memory image (every mip level, placed first-fit) as PSMCT32 rectangles of a 64-wide
buffer; the image's length in blocks is the footprint. An upload sends each rectangle in one
packet: its setup (BITBLTBUF with DBP = placement + the rectangle's page, DBW 1, PSMCT32; TRXPOS at
its x, y in that page, which keeps TRXPOS's 11 bits of y in range; TRXREG) and IMAGE tag, then its
words REF'd from the cooked file, the last tag ending the packet. Written at any block, the
rectangles put the image there unchanged, so TBP0 is the placement and each level's MIPTBP1/2
entry is the placement plus its cooked block. The loader writes the file back from the D-cache
before the cache first REFs it. A cooked palette (`create_cooked_palette`) is the slot's 256 words
already (CSM1 order, GS alpha): one copy into the slot on the PS2, CSM1 undone on the PC. The PC
decodes each level from the memory image with `gs_swizzle` into a Vulkan image's mips.

**Palettes** (CLUT slots) sit above the arena: `Config::max_palettes` slots of 4 blocks (a 16 x 16
PSMCT32 CLUT in CSM1 order), always resident. A palette changed since the last frame is uploaded at
the start of the next frame's chain (chain N has finished by then), and every indexed TEX0 loads
its CLUT (CLD=1, D-60).

**Counters** (the frame log): `tex uploads`, `tex upload kib`, `tex evictions`, `tex pass
evictions`, `tex repacks`, `tex overflows`, `tex fallbacks`, `tex resident kib`.

**Not yet:** state blocks for 3D materials (R3) take a fresh block when their texture moves; a state
block the chain already REFs is never rewritten. M9's streaming heap moves cooked textures' EE
copies (relocating their REFs) and draws a missing texture with its resident fallback.

**Rules carried over from the earlier ports:**
- TBW must be even for PSMT8/PSMT4.
- Size textures by their far-corner block.
- Normalized ST spans the power-of-two TW/TH, not the image size.
- Large S/T values lose precision on hardware (not in PCSX2), so per-face ST is rebased.
- Both GS contexts share one CLUT buffer.
- CSM1 swaps the middle two 8-entry blocks of each 32-entry group.

### 1.6 Display modes and VRAM profiles

VRAM is 4 MiB: 512 pages of 8 KiB.

| Mode | Profile (16-bit depth) | Fixed VRAM | Left for textures |
|---|---|---|---|
| NTSC 640×448 | 32/32 (2× CT32 + Z16S) | 350 pages, 2,867,200 B | 1,327,104 B |
| NTSC 640×448 | 32/16 (CT32 draw + CT16S display + Z16S) | 280 pages, 2,293,760 B | 1,900,544 B |
| NTSC 640×448 | 16/16 (2× CT16 + Z16) | 210 pages, 1,720,320 B | 2,473,984 B |
| PAL 640×512 | 32/32 | 400 pages | 917,504 B |
| PAL 640×512 | 16/16 | 240 pages | 2,228,224 B |
| 480p 640×480 | 16/16 | 240 pages | 2,228,224 B |
| 720p 1280×720 | 16/16 without depth (2× CT16, D-72) | 480 pages, 3,932,160 B | 262,144 B (224 KiB after the 32 CLUT slots) |
| 1080i 1920×1024 (two 1920×512 fields) | 16/16 without depth (2× CT16, FRAME) | 480 pages | 262,144 B (224 KiB after the CLUT slots) |
| 720p / 1080i (M10) | beam racing: one CT16 display buffer + strip Z16 | ≈ 260 / 300 pages | ≈ 2.0 / 1.7 MB (measure) |

- Page geometry: a PSMCT32 page is 64×32 pixels and a PSMCT16 page is 64×64, so a 640×448
  CT32 buffer is 10 × 14 = 140 pages and a CT16 buffer is 10 × 7 = 70 pages.
- `Depth32` (PSMZ32) doubles depth VRAM: 140 pages instead of 70 at 640×448, which leaves
  753,664 B for textures in 32/32. `DepthFormat::None` drops the depth buffer in any mode: 16/16
  NTSC then holds 140 fixed pages, 32/32 280.
- **Drawing without depth** (D-72): TEST keeps ZTE 1 with ZTST ALWAYS (ZTE 0 is prohibited),
  ZBUF is masked, and draws paint in the order they come: a game draws back to front (hires-cube:
  the floor, then a convex cube's faces turned to the eye, then the glow). A material's later
  passes still land on its first pass's pixels, since they are the same triangles. The PC has no
  depth attachment in that mode, so both platforms paint alike. `Renderer::texture_stats()`
  reports the mode's buffer and texture VRAM and the last frame's texture uploads and evictions
  (PS2). `Renderer::display_aspect()` is 4:3 in the SD modes and the canvas's ratio in the HD
  ones (square pixels on a 16:9 TV).

### 1.7 Hi-res beam racing (`gfx::hires`)

```
scanout ──▶ line 0 ──────────────────────────────────────────────── line 719
             [strip 0][strip 1][strip 2] ... [strip 11]   (64-row page strips)
beam:              ▲ here
GS redraws:  [strip 0 done][strip 1 drawing]       ← one strip behind the beam
             each strip = replay of frame N's chain with SCISSOR + ZBUF fixup;
             batches outside the strip are skipped via patched skip tags (StripClassifier)
```

```cpp
namespace ember::gfx::hires {
struct StripConfig { u16 strip_rows = 64; u16 strip_count; };
class StripClassifier {             // per batch: which strips its screen bounds touch
public:
    void classify(const dma::ChainRing& chain, std::span<const ScreenBounds> bounds);
    void patch_skips(u32 strip);    // rewrites skip tags in front of batches outside 'strip'
};
class BeamRacer {
public:
    bool start(const gs::DisplayMode& mode, const StripConfig& config);  // T1 H-blank counter + pass thread
    void submit_frame(const dma::ChainRing& chain, StripClassifier& classifier);
    void stop();
    const BeamStats& stats() const; // late strips, replay cost
};
}
```

Today's HD modes (D-72) have no depth buffer at all: two full 16-bit buffers. Beam racing (M10)
trades the second buffer for depth: there is one 16-bit display buffer at full output resolution,
and only a strip-sized depth buffer. Each strip is redrawn every field just behind the beam, by replaying the last finished
frame's DMA chain.
- **Timing.** EE timer T1 counts H-blanks and its interrupt wakes a highest-priority pass
  thread. quake2-ps2 found that an interrupt per H-sync line costs a quarter of the EE.
- **Per-strip work.** Each pass patches the chain's ZBUF writes and the skip tags.

The constraints are recorded up front, because doom3-bfg-ps2 rejected this technique for its
world rendering:
- The whole list replays once per strip touched, which multiplies VU1 and GS setup cost.
- Colour is 16-bit only.
- No full frame exists for framebuffer effects. Captures composite the strips.
- A late strip corrupts the picture instead of slipping a frame.

Hi-res therefore runs with its own content budget (menus, video, light 3D) and a watchdog that
falls back to 480p after repeated late strips. This is milestone M10.

### 1.8 PC low-level graphics (`ember::gfx::vk`)

Vulkan 1.2 with `VK_KHR_dynamic_rendering`, so it runs on MoltenVK on macOS. volk loads the API
(no SDK link), VulkanMemoryAllocator manages memory (its own `ember_vma` target, functions from
volk), and glfw provides the surface. Everything lives in `engine/pc/gfx/vk/` (D-45); code
outside it and `engine/pc/renderer/vk/` never sees a Vulkan header.

| Type | File | Role |
|---|---|---|
| `vk::Device` | `device.*` | Instance, validation messenger, physical and logical device, one graphics queue, the `VmaAllocator`, nearest and linear clamp samplers, and an immediate command buffer for init-time work (`begin_immediate`/`end_immediate`). Without a window it is **headless**: no surface or swapchain extension. |
| `vk::Swapchain` | `swapchain.*` | FIFO, UNORM colour, one render-finished semaphore per image. Recreated when the window's pixel size changes or the surface reports it out of date; a minimised window is "nothing to present". |
| `vk::FrameContext`, `vk::Frames` | `frame.*` | Two frames in flight. Each has a command buffer, a fence, an image-available semaphore, a descriptor pool and a 4 MiB upload buffer (vertices, staging) that its start resets, and a deletion queue its start empties. |
| `vk::Buffer`, `vk::Image` | `buffer.*`, `image.*` | VMA-backed. Upload and Readback buffers stay mapped. Images track an `ImageState`; every barrier comes from one table (`image_state_info`). |
| `vk::UploadQueue` | `upload.*` | Whole-image and buffer uploads: staged in the frame (copies recorded before its rendering), or, outside a frame or past its budget, through a staging buffer and the immediate command buffer. |
| `vk::PipelineDesc`, `vk::Pipeline` | `pipeline.*` | SPIR-V, vertex layout, `Blend::{Opaque, GsAlpha, Additive}`, depth (GREATER_OR_EQUAL against a buffer cleared to 0, as the GS's GEQUAL), attachment formats, push constants and one descriptor set. |
| pure helpers | `fit.hpp`, `pixels.hpp`, `bump_allocator.hpp`, `check.*` | The present pass's fitted rectangle, RGBA→RGB and GS palette conversion (CSM1, alpha 0x80→0xFF), the frame allocator, `VkResult` names. Host-tested. |

**Lifetimes** are explicit, not RAII: `init`/`shutdown` (`create`/`destroy`, or `retire` into a
frame's deletion queue). Every type that owns handles asserts in its destructor, in Debug builds,
that they were released, so a leak stops the run where the object dies.

**Validation** is compiled into every build; `renderer::Config::gpu_validation` turns it on
(`kGpuValidationDefault`: on in Debug builds, off in Profile and Release; `--gpu-validation
on|off`). It needs the layer installed; on macOS see §2.5.

**The frame** (D-57). The backend draws into a target of its own, a colour (`R8G8B8A8_UNORM`) and a
depth image (`D16_UNORM` for Depth16, `D32_SFLOAT` for Depth32, falling back to the other when the
device cannot attach it), then a present pass scales it into the swapchain image with the nearest
filter, aspect kept, black bars around it. The drawing size is `DisplayConfig::pc_resolution`:

| `PcResolution` | Size |
|---|---|
| `Console` (default) | The PS2 canvas for the mode (`renderer::console_canvas_size`): 640×448 NTSC and Auto, 640×512 PAL, 640×480 480p. Captures compare pixel for pixel with the PS2's. |
| `Window` | The window's framebuffer in pixels (1280×896 for a 640×448 window on a Retina display), following resizes. |
| `Fixed` | `pc_width × pc_height` (16 to 8192 a side). `--pc-resolution console\|window\|<W>x<H>`. |

A size or depth-format change recreates the target (and the scene pipelines for a new depth
format) at the next frame, retiring the old objects through the frame's deletion queue. Captures
copy the target, so `request_capture` and `capture_displayed` work the same headless or windowed.
The PC is always 32-bit colour: the 16-bit frame formats and interlacing are PS2 only.

## 2. Renderer (`ember::renderer`)

### 2.1 Public API (common to both platforms)

```cpp
namespace ember::renderer {
using TextureId = assets::Handle<Texture>;
using ModelId = assets::Handle<Model>;
struct Camera { Mat4 view; f32 fov_y, aspect, near_z, far_z; };
struct DrawInstance { ModelId model; Mat4 world; const Mat4* skin_palette; u16 joint_count; u16 flags; };
struct PointLight { Vec3 position; f32 radius; Vec3 color; };
struct DirectionalLight { Vec3 direction; Vec3 color; Vec3 ambient; };   // one per view
struct DebugLine { Vec3 a, b; Color color; };
struct DebugPoint { Vec3 position; f32 size; Color color; };
struct DebugLabel { Vec3 position; Color color; FixedString<32> text; };
struct DebugDraw {   // batched; compiled out of Release
    std::span<const DebugLine> lines;
    std::span<const DebugPoint> points;
    std::span<const DebugLabel> labels_3d;
};

class View {
public:
    void set_camera(const Camera& camera);
    void set_directional_light(const DirectionalLight& light);
    void add_model(const DrawInstance& instance);
    void add_light(const PointLight& light);
    void add_particles(const ParticleEmitterState& emitter);
    void add_debug(const DebugDraw& debug);
    void set_environment_map(TextureId sphere_map);
};

class Canvas {  // 2D: sprites, bitmap text, rects (HUD, menus, ImGui backend)
public:
    void triangles(std::span<const CanvasVertex> vertices);
    void sprite(const Sprite& sprite);   // texture, palette, dst, uv (texels), color, filter, address
    void rect(const Rect& dst, Color color);
    Vec2 text(FontId font, Vec2 position, Color color, u32 scale, const char* fmt, ...); // a sprite a glyph
    Vec2 text_size(FontId font, u32 scale, const char* text) const;
    void set_scissor(const Rect& rect);
};

struct DisplaySettings { /* resolution, interlace, frame/depth format, output */ };
class Renderer {
public:
    bool init(const Config& config);
    void begin_frame();
    View& main_view();
    Canvas& canvas();
    void end_frame();                                        // cull → sort → plan textures → build → kick
    void set_display_mode(const DisplaySettings& settings);  // applied at the next frame boundary
    const FrameStats& stats() const;                         // fps, period, max, work (30 frames)
    FontId create_font(const FontImage& image);              // a baked font (ember_add_font)
    FontId debug_font() const;                               // Terminus 16 Bold, made at init (D-62)

    // Static meshes (R3, D-63): lit per vertex, up to three passes a material; 3D draws go
    // before the canvas, which is never depth tested.
    StaticMeshId create_static_mesh(const StaticMeshDesc& desc);  // copied into the backend's form
    void set_camera(const Camera& camera);                         // view, fov, aspect (0: display's), near >= kMinNear
    void set_lights(const Lights& lights);                         // sky/ground ambient, directional, 4 points
    void draw_static_mesh(StaticMeshId mesh, const Mat4& transform, const Material& material);
    f32 display_aspect() const;                                    // 4:3 on PS2, the drawing size's on PC

    // Displaced surfaces (R6, D-66): a baked DisplacementImage over a flat square, its points
    // moved out by the draw's height at 1, 2, 4 or 8 quads a patch side; drawn with the 3D draws.
    DisplacedSurfaceId create_displaced_surface(const DisplacedSurfaceDesc& desc); // image borrowed
    void draw_displaced_surface(DisplacedSurfaceId surface, const Mat4& transform, const Material& material,
                                const Displacement& displacement);          // height, quads, wire

    // Textures and palettes (R1, D-61; A3, D-69): outside frames, the pixels borrowed until destroy.
    TextureId create_texture(const TextureDesc& desc);       // Rgba32, Indexed8/4, Rgba5551; one level
    TextureId create_cooked_texture(const CookedTextureDesc& desc); // an .etex: every level, rects
    bool update_texture(TextureId texture, std::span<const u8> pixels); // runtime textures, next frame
    void destroy_texture(TextureId texture);
    PaletteId create_palette(std::span<const PaletteColor, 256> colors);
    PaletteId create_cooked_palette(std::span<const u32, 256> clut);   // CSM1 order, GS alpha
    void update_palette(PaletteId palette, std::span<const PaletteColor, 256> colors); // next frame
    void destroy_palette(PaletteId palette);
};
}
```

**Texture formats and mips** (M4 A3.2, D-69, D-70). `Indexed8` (PSMT8), `Indexed4` (PSMT4: two
texels a byte, the first in the low nibble, reading its palette's first 16 colours, which CSM1 puts
in the slot's first 8 x 2), `Rgba32` and `Rgba5551` (PSMCT16, TEXA's TA0 0 and TA1 0x80; the PC
expands each channel by `<< 3`, as PCSX2 does). Indexed runtime textures are at least 128 wide
(their TBW is even); cooked ones place their levels in the memory image as the GS addresses them.
Runtime textures have one level; mipmaps come from cooked textures. `MipFilter { None, Nearest,
Linear }` on `Sprite` and `MaterialPass` chooses between levels as the GS does (nearest rounds the
LOD, linear blends two; LOD ≤ 0 magnifies), MXL = levels − 1.

**Per-pixel LOD** (D-70): TEX1.LCM 0, L 0, so the GS takes LOD = log2(1/Q) + K per pixel, with Q
= 1/w from StaticLit's and Displace's STQ. K is set per draw (renderer/texture_lod.hpp): log2 of
the texels a world unit (sqrt(w·h) × the mesh's UV density, sqrt of its UV area over its model
area, measured at `create_static_mesh`; a displaced surface's from its side) over the transform's
smallest scale, minus log2 of the pixels a unit covers at w = 1 (focal_y × drawing height / 2),
in TEX1's 7.4 fixed point. A sprite (Q = 1) takes K = log2(texels per pixel). The PC's fragment
shaders compute the same LOD from `gl_FragCoord.w` and K. Mipmapped draws write MIPTBP1/2 with TEX0:
sprites take up to 11 registers, and each StaticLit/Displace pass's A+D block is 9 (TEX0, TEX1,
MIPTBP1, MIPTBP2, CLAMP, ALPHA, TEST, ZBUF, PRIM), the draw header 49 qwords.

### 2.2 Frame flow

```
View(s) ─▶ visibility (world sections/portals + VU0 frustum) ─▶ LOD ─▶ light assignment (N nearest)
       ─▶ DrawItem list ─▶ radix sort by key ─▶ TextureCache plan ─▶ Backend::submit (DisplayList)
sort key (u64): [view:3][layer:3][pipeline:4][material:14][texture:16][depth:24]
```

```cpp
enum class PipelineId : u8 { Static, StaticLit, Skinned, EnvMap, Particles, Sprite, Sky, Debug, Count };
struct DrawItem { u64 sort_key; u32 instance; u16 batch; PipelineId pipeline; };
```

Layers run in this order: sky, opaque world, opaque entities, environment-map passes,
translucent back to front, particles, debug, 2D canvas.

### 2.3 Pipelines

A pipeline is a VU1 program, a cooked vertex layout and an EE-side instance function, in the
style of Renderware Sky2's predefined pipelines:

| Pipeline | Use | Lighting / notes |
|---|---|---|
| **Static** | world geometry | Cooked VIF packets are REF'd straight from EE copies, so there is no per-frame vertex work. Hybrid topology (unique vertices + u16 strip index stream). Lightmapped. |
| **StaticLit** | props, graybox geometry | Per-vertex lighting: one directional light plus ambient, plus up to 4 point lights, on VU1 |
| **Skinned** | animated characters | EE/VU0 composes joint matrices; a palette of ≤ 24 joints per batch goes in CNT payload; VU1 skins, then lights like StaticLit |
| **EnvMap** | optional second pass on Static/StaticLit/Skinned materials | VU1 generates sphere-map UVs from the view-space normal; additive or masked blend |
| **Particles** | effects | VU1 evaluates stateless emitters (`position = f(seed, t)`) and expands sprites; the EE sends only emitter parameters. Stateful simulation on VU0 micro mode is an M8 experiment |
| **Sprite** | `Canvas` 2D, ImGui | GIF PACKED, per-command scissor |
| **Sky** | sky dome/box | drawn first, depth write off |
| **Debug** | `add_debug` lines, points, 3D labels | compiled out of Release |

**Dynamic lightmaps** (quake2-ps2 style). Lightmap pages touched by dynamic lights or animated
light styles are recomposited on the EE from their baked layers. Only dirty pages upload again,
within a per-frame budget. The GS has no colour×colour blend (`(A−B)·C + D` with a scalar C),
which is why lightmaps are intensity atlases with chroma per vertex. Slice v1 uses vertex
lighting only; lightmaps arrive in milestone M8.

**Materials** are compiled by the cooker into pass tables: base texture, blend mode, alpha
test, fog, two-sided, environment map. Alpha 1.0 is `0x80` on the GS.

### 2.4 Platform backends

`renderer::Backend` has the same members on both platforms.
- **PS2** (`engine/ps2/renderer/backend.*`): turns the sorted `FrameData` into a `DisplayList`.
- **PC** (`engine/pc/renderer/vk/backend.*`, one rendering API per build: D-45): records Vulkan
  command buffers from the same `FrameData`. Cooked PS2 data is converted on load ([streaming.md §4](streaming.md#4-pc-load-time-conversion)).
  Textures keep their palettized look (an R8 index texture plus a palette in the shader), so
  both platforms show the same art.

### 2.5 Minimal renderer (pre-M3)

The game framework ([game.md](game.md)) needed something to draw with before M3, so the first
slice of this API exists already, under the same names:

```cpp
namespace ember::renderer {
struct Config { u16 width, height; DisplayConfig display; const SplashImage* splash;
                bool gpu_validation; };                 // PC only: Vulkan validation
struct CanvasVertex { Vec2 position; Color color; };   // pixels, origin top-left, y down
class Canvas   { public: void triangles(std::span<const CanvasVertex> vertices); };
class Renderer { public: bool init(const Config&, sys::Window&); void begin_frame();
                 void set_clear_color(Color); Canvas& canvas(); void end_frame();
                 bool set_display(const DisplayConfig&);   // at the next begin_frame
                 void request_capture(Image&);             // filled by the next end_frame
                 void hold_splash(u32 min_ms); u16 width() const; u16 height() const; };
}
```

- `Renderer` and `Canvas` are common code (`engine/renderer/`). Canvas vertices go into fixed
  storage (`kMaxCanvasVertices`, 768); past that, triangles are dropped with one warning per frame.
- `renderer::Backend` has **one declaration** (`engine/renderer/backend.hpp`) and one definition
  per platform. Each backend keeps its state in its `.cpp`, so neither ps2sdk nor Vulkan headers
  reach game code (D-31). `sys::Window` follows the same pattern.
- **PS2** (`engine/ps2/renderer/backend.cpp`) runs on `gs::Device` (§1.1) and `dma::Frames`
  (§1.2): each frame is one chain of a DIRECT block (the environment and the clear), the VU1 frame
  constants (§1.4), then the canvas triangles in batches of up to 75 vertices through
  `ps2/gfx/vu1progs/canvas_triangles.vusl` (bound once a frame; each batch unpacked inline at TOPS,
  then MSCAL, with no FLUSH between them), and the FLUSH/FINISH terminator. Canvas commands draw in
  their order: sprites and rects as A+D packets through Passthrough (so they stay ordered with the
  triangle batches on PATH1), their textures planned and committed by the texture cache (§1.5) and
  changed palettes uploaded at the chain's start. Sprites are clipped to the canvas first, their
  texels cut in proportion (`renderer::clip_sprite`, `renderer/batching.hpp`): the GS window's
  12.4 registers hold only 4096 pixels, and one wholly off the canvas is neither planned nor drawn.
  A sprite cut at the canvas edge samples slightly differently (up to 2 levels in bump-cube's
  glow), so the PS2 references were blessed again with the clip. Frames are pipelined (D-58): the next frame's kick shows this one
  (double-buffered, or the 32/16 copy). Alpha-blended with `(Cs - Cd) * As + Cd`.
- **PC** (`engine/pc/renderer/vk/backend.cpp`, on §1.8's types): the canvas triangles into the
  render target from the frame's upload buffer (`shaders/canvas.{vert,frag}`, the same blend
  equation), then the present pass (`shaders/present.{vert,frag}`). Sprites, rects and the splash
  draw through `shaders/sprite.{vert,frag}`, which maps pixels to texels as the GS does, fetches and
  addresses texels itself (Repeat, Clamp) and filters an indexed texture after its palette lookup;
  texels and palettes stay in the GS scale and the shader rescales alpha (D-61). Textures are
  resident images (`R8_UINT` or RGBA8), palettes 256×1 images rewritten in the frame after an
  update. The splash is the same 512×192 index image and CSM1 CLUT as on PS2, drawn at a whole
  multiple of 1:1. Shaders compile with `glslc` (`ember_add_shaders`). A
  `sys::Window` that was never initialized runs the backend headless, as the unit tests do.
- `Color` alpha is stored in the platform's native scale (`kColorAlphaOpaque`: 0x80 on the GS,
  0xFF on PC), built with `Color::opaque`/`Color::translucent`, so no backend converts it (D-27).
- **Text** (R2, D-62): a font is a `FontImage` baked by `ember-font` (`ember_add_font`): printable
  ASCII in an `Indexed8` atlas, palette 0 transparent, 1 the glyph (white, so the text's colour
  modulates it), 2 a one-pixel shadow. `Renderer::create_font` makes a texture and a palette of
  it; the debug font is made at init. `Canvas::text` writes one sprite per non-space glyph,
  `scale` times its cell, its uv 1/16 texel short of the cell so magnified glyphs never sample the
  next cell; a character the font lacks draws as `?`. Every glyph is a sprite, so
  `kMaxCanvasSprites` is 2048. The PS2 writes TEX0, TEX1, CLAMP and PRIM only when they change
  from the previous sprite of the run (a glyph is RGBAQ, UV, XYZ2, UV, XYZ2); the PC binds the
  sprite pipeline once a run and a new descriptor set only when a sprite's images change.
- **Frame stats** (`frame_stats.hpp`): `Renderer::end_frame` times each frame from the previous
  present: its period to this present and its work to the `end_frame` call (update and render,
  without the vsync or GPU wait). `FrameClock` keeps the last 30; `stats()` gives their means, the
  longest period and fps, in every build. `renderer::draw_stats` draws them in the debug font
  (`--stats`).
- On macOS, Homebrew's validation layer manifest names its library without a path; run with
  `DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib` to load it. Without it the backend logs a
  warning and runs unvalidated.

### 2.6 Palette lighting and displacement (M3 samples, D-60)

The rest of M3 builds two samples (roadmap R1-R6); each phase's plan fills in its part here.

- **Palette textures.** `Indexed8` textures with `Palette`s the game rewrites every frame. On PS2 each
  palette has a CLUT slot uploaded at frame start, and every indexed TEX0 uses CLD=1; on PC an
  `R8_UINT` index image and a 256×1 palette, filtered after the lookup as the GS filters (the
  sprite pipeline, which the splash's became). Built in R1 (§1.5, §2.5).
- **Per-texel lighting by palette** (`samples/bump-cube`, built in R5, D-65). A normal map is 256
  palette normals (k-means, tangent space, NormalGL) and an index per texel. Each frame the EE
  lights a visible face's normals into that face's own palette
  (`renderer::light_relief_palette`, `renderer/palette_lighting.hpp`), and the face draws three
  passes, all over the one lit vertex colour VU1 computes once (D-60):

  | Pass | Texture | Function | Blend | Result |
  |---|---|---|---|---|
  | 1 | colour map, its baked palette | Modulate by the vertex light | Opaque, writes depth | Cd = colour × flat light (sky, fill, point lights with falloff, per vertex) |
  | 2 | normal map, the face's palette | Modulate (vertex alpha 0x80: As = the palette's alpha) | `MultiplyDest` | Cd × relief |
  | 3 | normal map, the same palette | Modulate by the vertex light | `Add`, FIX 128 | + highlight × vertex light (its window) |

  The palette's **alpha is the relief**: the light a normal gets over the light the face's own
  normal gets, both counting the hemisphere ambient, the directional light and the point lights by
  luminance, `(A(n) + Σ lum(Iᵢ)·max(n·Lᵢ, 0)) / (A(N) + Σ lum(Iᵢ)·max(N·Lᵢ, 0))`, with 0x80 = 1 and
  clamped at 0xFF. A texel facing the way the face does is exactly 0x80, so pass 2 leaves pass 1's
  per-vertex falloff and the lights' colours alone and adds only the texel's shape; the GS's
  `MultiplyDest` takes one alpha, so the relief cannot carry colour. Its **RGB is the highlight**,
  Blinn-Phong `Σ Iᵢ · max(n·Hᵢ, 0)^p · max(n·Lᵢ, 0) · strength` in 0..255, with p a power of two
  (repeated squaring, no `pow` on the EE). Every light is taken at the face's centre (direction,
  falloff, half vector), which suits a surface small next to its distance from the light. The
  lights are moved into the face's tangent space once (`cube_face_frame`, `TangentFrame`), so a
  palette normal costs a few dot products. Bilinear filtering of the looked-up colours makes the
  light move smoothly over the relief.
- **Displacement** (`samples/displace-cube`, built in R6, D-66). `ember-tex displacement` bakes a
  height map into a `renderer::DisplacementImage` (cooked as an `.edis` since A3.4, D-71): a square surface of 8 x 8 patches, each level (1,
  2, 4 or 8 quads a patch side) its own points, the map box-filtered over the level's spacing with
  that level's central-difference gradients, the heights fading to 0 at the borders so cube faces
  meet; and the relief the finest level leaves out (the map minus its bilinear surface) as 256
  normals made at a depth. A displaced surface at height H, half extent e and frame (T, B, N) puts
  its point (i, j) at `base + N H h` with the normal `normalize(N - T (H / 2e) gs gu + B (H / 2e) gs
  gv)` (renderer/displacement.hpp, the reference both backends match). VU1's `Displace` (§1.4) sends
  each patch as strips or as clipped triangles; the PC's `displaced.vert` reads the same points by
  vertex index and draws each patch's rows as strips with primitive restart, the same diagonals, and
  wire mode as line strips over the same indices. Each frame the relief's normals are scaled to the
  height drawn (`renderer::scale_relief`, `relief_scale`) and lit into the face's palette as above;
  the passes are bump-cube's, over the displaced points' lit colour. The relief is taken against the
  surface's own normal, not the displaced one: an approximation that holds for the fine relief,
  as bump-cube's holds for a face.
- **Blends** (`PassBlend`, built in R3) are the subset the GS's `(A - B) * C + D` expresses with C
  a scalar alpha. GS alpha 0x80 is 1.0 and palette alphas go to about 2. The PC rescales in
  `static_mesh.frag`, so its render target stays RGBA8:

  | PassBlend | GS ALPHA | PC blend state | PC shader writes |
  |---|---|---|---|
  | Opaque | off (PRIM.ABE 0) | off | Cs |
  | Alpha | (Cs - Cd) * As + Cd | SRC_ALPHA, ONE_MINUS_SRC_ALPHA | Cs, min(As, 1): the GS extrapolates past 1, the PC clamps |
  | MultiplyDest | (Cd - 0) * As + 0 | src * DST_COLOR + dst * SRC_ALPHA | rgb = a = As / 2: the sum is Cd * As, exact to As = 2 |
  | Add | (Cs - 0) * FIX + Cd | ONE, ONE | Cs * FIX (the sum clamps as COLCLAMP does) |

  Modulate is `Ct * Cv / 128`, clamped, as the GS computes it; the PC passes vertex colours
  without perspective correction, as the GS interpolates Gouraud colour.
- **Passes on VU1.** A batch is transformed and lit once; its output windows are kept and kicked
  again for each pass, behind that pass's A+D block, as displace.vsm does. Running the program once
  a pass is the fallback if keeping the output costs too much data memory.

