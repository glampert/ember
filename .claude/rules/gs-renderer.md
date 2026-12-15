---
paths:
  - "engine/ps2/gfx/**"
  - "engine/ps2/renderer/**"
  - "engine/renderer/**"
  - "tools/crates/ember-gs/**"
  - "tools/crates/ember-tex/**"
  - "tools/crates/ember-vif/**"
---

# GS renderer facts

Architecture lives in docs/architecture/rendering.md; this file is the hardware traps. PCSX2 hides
many of them (see testing.md): validate GS display, texture-precision and coherency work on a console.

## Pixel and depth formats, VRAM geometry

- **Frame and depth formats pair by group** (GS manual 2.5.4): `PSMCT32/24/16S` only with
  `PSMZ32/24/16S`; `PSMCT16` only with `PSMZ16`. The 32-bit profile's 16-bit depth is `PSMZ16S`.
  `gs::Device::init` rejects other pairs. A mixed 16-bit colour / 24-bit Z layout corrupted on
  hardware while looking right in PCSX2. (quake2-ps2 gs-renderer, LESSONS_LEARNED ch. 5)
- Page sizes: PSMCT32 64x32, PSMCT16/16S 64x64, PSMT8 128x64, PSMT4 128x128. **Pad framebuffers to
  whole page rows** (32 lines for CT32, 64 for CT16): 480 lines of CT16 is 7.5 page rows and spills
  into the next buffer unless reserved as 512. Never size by `w*h*bpp/8192`.
- **VRAM is addressed in 256-byte blocks**, not pages; any block-aligned TBP is valid. Size a texture
  by its far-corner block (`footprint`), not whole pages (this cut one level's walls from 2024 KB to
  1391 KB). PSMT8's block order equals PSMCT32's.
- **TBW must be even for PSMT8/PSMT4** (128-pixel stride); narrow 8-bit textures round their stride
  up for TEX0 and the upload. A transfer needs `dest_width >= 64` (DBW = width >> 6).
- GS pixel centres sit at integer window coordinates, texel centres at +0.5. A LINE draws its start
  pixel but not its end. COLCLAMP is on, so sums saturate.
- Pixel models for tests: PSMCT16 stores five bits per channel after every blend (capture expands 5
  to 8); FBMSK uses the 32-bit layout for CT16 too (R 7:3, G 15:11, B 23:19, A 31).
- Texture residency is the budget: the number that matters is the largest free slot, not total free
  pages. PSMCT16 halves opaque art but has a single alpha bit; PSMT8 is the workhorse (quarter-size
  bodies, full CLUT alpha). Size art to on-screen footprint, not source resolution.
- Anamorphic storage (one axis squeezed) is valid; loaders must report logical, not stored, sizes.
- Embedded DMA payloads need 16-byte alignment per blob (ps2-platform.md, alignment).

## CLUTs

- **CSM1 reorder:** in every 32-entry group the two middle 8-entry blocks swap:
  `(i & ~0x18) | ((i & 0x08) << 1) | ((i & 0x10) >> 1)`, its own inverse (`ember-gs` does it at
  cook time). Scrambled but stable colours mean a missed reorder.
- A CLUT uploads as a 16x16 `PSMCT32` image: 4 blocks at CBP (blocks = word address >> 6), DBW 1.
  Reserve CLUT slots as 32-bit regardless of the texture's PSMT8.
- Opaque CLUT alpha is `0x80`, not `0xFF`. All mip levels of a PSMT8 texture share the base's CLUT.
- **Both GS contexts share one CLUT buffer.** A page's TEX0 with CLD=1 loads its CLUT, so a pass
  that kicks it must do so only after the base pass's windows; never put it in a material's A+D packet.
- **CLD policy must be one per renderer.** doom3-bfg-ps2 wrote CLD=1 on every textured TEX0;
  quake2-ps2 bound every indexed TEX0 with CLD=4 (compare CBP0) and seeded CBP0 with a CLD=2 TEX2.
  With CLD=4 a bind of a CLUT whose contents changed keeps the stale copy (the compare is on the
  address only): change CLUT contents only between frames after a fence, and seed again. Mixing
  policies leaves CBP0 stale. CLD is ignored for non-indexed formats. Pick and document one.
- To diagnose colour corruption compare PCSX2's hardware and software renderers: if both agree on
  the wrong output, suspect data, DMA alignment or CLUT binding. Use a sharp grid probe (distinct
  colours at neighbouring entries) rather than a smooth ramp.

## Alpha, blending, depth

- **Alpha 0x80 = 1.0**; 0xFF is about 2x overbright. Convert engine alpha with `a >> 1` (or
  `(a*128+127)/255`). Vertex RGB 0x80 is identity in MODULATE. Bypassing library conversions needs
  the GS scale; alpha stored in textures converts 0..255 to 0..128 before upload.
- ALPHA computes `(A - B) * C + D` with **C a scalar alpha** (As/Ad/FIX), never a colour. Colour x
  colour (a two-texture multiply, GL `SRC_COLOR`) is not expressible: that is why lightmaps are
  intensity atlases with chroma per vertex. Check before promising any blend.
- PRIM.ABE is a per-primitive bit: set it per emission; a global enable blends opaque fills ~2x bright.
- Alpha-zero blending can still re-dither RGB16 and write a different value; colour suppression must
  preserve depth and destination-alpha behaviour.
- There is no separate depth-test enable: disabled depth is `ZTST=ALWAYS`. **TEST.ZTE must be 1**
  (ZTE 0 is prohibited though PCSX2 tolerates it); every primitive writes TEST. ZTEST is
  GREATER_EQUAL with the near plane at the maximum depth value.
- Equal world planes do not give equal raster depth. Coplanar overlays: same coordinates, base first,
  overlay with LEQUAL-equivalent test and depth writes off; never fake painter order with offsets.
  Keep temporary depth tolerances out of later passes. 16-bit Z z-fights thin double-sided geometry;
  cull back faces rather than choosing one cull face for everything.
- Untextured vertex colour 0x80 is half brightness until a MODULATE pass makes it 1.0. A `GifWriter`
  `set_register` costs two qwords (own tag + A+D): size `begin_direct` accordingly.
- GS dithering (DIMX/DTHE) is needed for 16-bit framebuffers; gate it to 16-bit layouts and pack
  DIMX by hand (3-bit signed entries, `(u64)((u32)v & 0x7) << (i * 4)`). Texture-space dither does
  not survive bilinear magnification.

## Texture coordinates and sampling

- **Normalized ST spans the TEX0 TW/TH extent**, the image rounded up to a power of two, not the
  image (276x194 samples as 512x256). Scale with the POT size; a tiling non-POT texture needs
  resampling at cook time. Texel (UV) coordinates are unaffected.
- **PACKED ST's Q reaches the GS only with the next PACKED RGBAQ write.** A vertex of ST + XYZ2
  alone draws with a stale Q and textures slide with the camera. Write RGBAQ after ST even if the
  colour is unused (DECAL).
- **Keep S/T small.** Large values lose precision on hardware (not in PCSX2): walls warped and swam
  at repeat counts up to 160. Rebase each face's ST by whole repeats at cook time so the smallest
  lands in [0,1); wrap integer tile counts out of scrolling UVs. Non-linear per-vertex terms (water
  warp) are evaluated at the corners before clipping and shifted by whole repeats after.
- State filter and wrap per asset explicitly. Point-sample font atlases and 1x1 solid textures
  (bilinear 1x1 flickers on hardware).
- Mips: each level has its own TBP/TBW through MIPTBP1/2 (PSMT8 TBW stays even); `TEX1.MTBA`
  auto-layout only handles square sizes. Bilinear needs every level >= 8 texels
  (`MXL = min(3, log2(min(w,h)) - 3)`). With LCM=0, `LOD = log2(1/Q) + K`; for fixed LOD use
  LCM=1 with `K = level << 4`. Store MIPTBP with the texture's state, and rebuild whole pyramids
  after any layout wipe. Atlas cells must stay isolated at every mip level. Real trilinear bands
  faintly on hardware; PCSX2 shows it smooth, so verify with a mip-tint probe.

## Transfers, ordering, VIF/GIF

- **SCISSOR does not clip HOST->LOCAL uploads**; writes past the destination width wrap in VRAM
  (a 640-wide CT32 buffer wraps to `(x-640, y+32)`).
- **One XGKICK with several GIF tags: only the last tag may set EOP** (the GIF stops at the first
  EOP). Keep PRE=1 on each tag; on the VU OR `0x8000` into the last tag's address after the loop.
- VIF1 decodes a DIRECT block as soon as it arrives, so a DIRECT is **not ordered** against geometry a
  previous batch has yet to XGKICK. Per-batch GS state rides in the VU output packet; a bare DIRECT
  state block only at frame start or after an explicit `FLUSH`. Uploads are preceded by `FLUSHA`.
  The state-block pattern is rendering.md section 1.2.
- A texture that moves within a pass takes a fresh state block from the pool; **never rewrite a state
  block the chain already REFs** (DMA reads it later). Dirty re-upload, eviction and destruction
  drain/FINISH queued TEX0 references first; uploads retire PATH2 before synchronous PATH3 chains.
- All packet reservations leave room for the final EOP and the 4-qword FINISH/END terminator. Check
  emitted packet counts, types and payload sizes. A variable-output VU loop must emit well-formed
  GIF packets, including deliberate empty completion tags (NLOOP 0, EOP 1).
- Memory the in-flight chain reads must stay untouched until `chain_done`: state blocks are per
  drawing context, texture copies wait for the fence. Program uploads REF code that never changes
  (`vu::ProgramManager::bind` writes them into the frame's list, D-59), so nothing of theirs is
  rewritten. Resetting a cursor inside a helper can overwrite an earlier draw; reserve storage first.
- Device init resets/claims VIF1 and GIF along with the GS (CSR reset alone stalled PATH2 DIRECT).
- **Every wait on the graphics path goes through gfx's wait helpers** (`dma::wait`, `dma::Frames`'
  kicks and `wait_idle`, the fromSPR drain,
  `gs::wait_finish`, all built on `gfx::wait_until` in `engine/ps2/gfx/wait.hpp`; a wait that must
  recover, as VRAM capture's, uses `wait_until_for`). With `EMBER_ENABLE_GPU_DUMP` they give up after a second and dump the path (D-52,
  core.md §2); a bare `dma_channel_wait`/`draw_wait_finish` spin is a silent hang. A renderer
  hands the dumps its chain and a `describe_vu1` through `debug::gpu::set_context`.
- The GIF's tag registers (`GIF_TAG0-3`, `GIF_CNT`, `GIF_P3TAG`) are readable only while the GIF
  is paused (`GIF_CTRL.PSE`); PCSX2 does not care, a console returns junk. Resume after.
- Frame completion has three distinct events: construction flush, FINISH (rendering done) and
  vblank/scanout. A SIGNAL marker and FINISH differ. Double buffering is storage, not a completion
  proof; reuse a buffer only after its consumers retire.
- Frames drawn with a latency present show only when the next `begin_frame` runs: draw one-off
  frames that nothing follows (loading plaque, save notice) with an immediate present.
- Every 2D to 3D switch is a GS sync point; flush pending 2D before any 3D emission (2D packets bake
  VRAM addresses that mid-frame uploads can evict).
- **VRAM readback** (`Device::capture`): BITBLTBUF/TRXPOS/TRXREG/FINISH/TRXDIR=1 on PATH2 behind
  MSKPATH3 and FLUSHA; wait for FINISH and an empty VIF1 FIFO; set `VIF1_STAT.FDR` and `BUSDIR`;
  receive by VIF1 DMA; restore both and unmask PATH3. Nothing may be in flight; the target is whole
  64-byte lines (sync before, invalidate after). Read the IMR with `GsGetIMR` first (ps2-platform.md).

## Display modes

- Ember links no libgraph (D-55): `gs::Device` calls `SetGsCrt` and writes the display registers
  from `gs::display_timing` (pure, host-tested). libgraph's `graph_initialize` always took the
  console's region. Interlaced FIELD mode shows 448 lines on NTSC and 512 on PAL; DX/DY are
  652/50 (NTSC) and 680/72 (PAL), libgraph's values. The present clock's field rate follows the
  chosen standard.
- 480p: `SetGsCrt(0, 0x50, 1)`, never libgraph's `graph_set_screen` (it sets DW to the whole 1440
  VCK, 720 pixels at the wrong magnification). Write DISPLAY1/2 directly: the
  magnification that fits (MAGH register 1 = 2x, MAGV 0), the picture centred, plus the BIOS's
  `_GetGsDxDyOffset`. `DISPLAY.magH` is 2x for progressive and 4x (register 3) for 640-wide
  interlaced; a stale value doubles the image width on hardware. With the filter off only read
  circuit 2 is on: write both DISPFBs at row 0.
- FRAME mode (`SMODE2.FFMD = 1`) draws a half-height buffer shown whole on every field (no flicker
  filter). 1080i needs `SMODE2 = (1,1,0)` after `SetGsCrt`.
- The interlace flicker filter is the two-read-circuit merge: both circuits on the same framebuffer,
  circuit 2 offset one line (`DISPFB2.DBY = 1`, DISPLAY2 one line shorter), circuit 1 merged over
  it at a constant alpha (`PMODE.MMOD = 1`, `ALP = 0x70`, `SLBG = 0`), as libgraph's
  `graph_set_framebuffer_filtered` does.
  Gate it off in progressive modes; repoint **both** circuits on every flip (or two frames blend and
  ghost); a live re-centre must move DISPLAY1 with DISPLAY2.
- **GS privileged registers are write-only**: recompute DISPLAY's DY, never read it back. The screen
  offset is DISPLAY's DX/DY; PCSX2 ignores it unless `pcrtc_offsets`, and a VRAM capture never shows it.
- **BGCOLOR** (margins outside the framebuffer) is not touched by clears and not reliably by a soft
  reset: write it with a 64-bit store to physical `0x120000E0` (not a kseg1 alias), and let the
  display owner keep it. A flash confined to the margins is display state, not framebuffer contents.
- The framebuffer on screen from `init` until the first present shows whatever VRAM holds: draw the
  boot splash in the exact layout of frame 0, or clear it before enabling output; black-bracket mode
  transitions so uninitialized buffers never scan out.
- **Mode change = restart, never relayout.** `Device::restart` between frames (shutdown, init,
  `vu::invalidate`, textures evicted and re-uploaded). Laying buffers out again under a running GS
  made PCSX2's hardware renderer return stale old-format targets. Drain queued geometry and presentation
  before the restart.
- The vsync wait sleeps on a semaphore; the INTC handler signals it and CSR VSINT confirms the edge.
  Never turn it back into a spin.

## Hi-res strip rendering (`gfx::hires`)

Rules any code in the chain must respect while `hires::active()`; design in rendering.md section 1.7.
- The chain is replayed once per strip per field behind a prologue that sets FRAME, ZBUF, XYOFFSET,
  SCISSOR and TEST for both contexts: nothing in it may refer to one strip, nothing may be kicked
  mid-frame, and its clear is the prologue's. A new ZBUF/FRAME/XYOFFSET/SCISSOR write in the chain
  needs a fixup entry so every pass patches it.
- The picture is centred on X = 2048 (`XYOFFSET.x = 2048 - W/2`): the 0.8 guard band overflows 12.4
  fixed point past ~820 pixels. 2D emitters subtract the origin shift.
- GS traffic outside the chain (uploads, CLUT writes, readbacks) takes the GS lock; the texture cache
  pins both the frame being built and the one replayed.
- A draw reaching only some strips starts with a skip tag patched per pass; a skipped draw must leave
  nothing a later one relies on, so each draw re-uploads its VU constants and carries its GS state.
- A late pass tears its strip; it must never stall (wait on a semaphore the FINISH interrupt signals).
  Count lines on EE timer T1, not HSINT. Each pass costs about the whole frame's VU1 work unless
  culled; judge on a console, with component/HDMI output (the composite cable carries none of it).
- PCSX2 differences: its hardware renderer keys targets by FBP and shows only strip 0 live; the
  software renderer has one VRAM as a console does; judge strips by captures read back per pass.

## Vertex data and clipping contracts

- The projection maps the screen to +-(width/4096, height/4096): the GS's 4096-pixel window is the
  guard band. Preserve perspective STQ through clipping and the original triangle diagonal when
  changing primitive representation.
- A clipper's output capacity is part of its input contract. Silently dropping an overflowing fan
  loses giant polygons that come and go with camera position; bound input (EE pre-clip) or spill
  inside VU1, and give any silent-by-design drop a counter in the log.
- Keep UV magnitudes bounded; pad texture formats and CLUTs for the real resident budget.
- Vertex colour channels have one semantic owner each (opacity vs fog vs secondary-material
  strength). Lit kernels may discard per-vertex alpha in the last instruction before the GS.
  (LESSONS_LEARNED ch. 20, ch. 26)
