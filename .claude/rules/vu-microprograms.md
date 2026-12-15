---
paths:
  - "engine/ps2/gfx/vu/**"
  - "engine/ps2/gfx/vif/**"
  - "engine/ps2/math/**"
  - "cmake/EmberVu.cmake"
  - "tools/crates/ember-vif/**"
---

# VU microprograms and VU0 inline asm

VU1 programs are written in VUSL (a GLSL-like language), compiled by `oxide-vusl` from the
`external/oxide-vcl` submodule. Docs for the language, per-construct cost and the generated header
live in that repo (`docs/VUSL.md`, `docs/VUSL_COMPILER.md`).

## Build pipeline and the generated header

- Programs: `engine/ps2/gfx/vu1progs/*.vusl` (the doom3/quake2 `vu1progs` convention, D-29) and shared `*.vush`. CMake
  (`ember_add_vu_programs`) runs `oxide-vusl --warnings-as-errors --header=<bin>/vu/<name>.vusl.hpp
  -o<name>.vsm` then `dvp-as` to an object. The code lands in `.vutext`; `.vudata` is empty.
- **The generated header is the EE/VU contract.** Take VU data-memory addresses, double-buffer
  BASE/OFFSET, batch-state offsets, window addresses and library entry addresses from it, and make
  EE structs `static_assert` against it (frame constants are the generated struct). A layout
  changed in a `.vush` must fail the build, not the screen. Where the EE needs a whole-vec4 view of
  a struct, keep it EE-side and static-assert it against the generated one.
- EE objects have an order-only dependency on the generated headers (`-MMD` tracks them after).
- **Check the build's exit status.** oxide-vusl writes all its files or none, so a failed VU build
  leaves the previous `.vsm`/`.o` in place; a failed VU step must fail the whole build so stale
  objects are never linked. If a VU change does not take effect, compare the `.vsm` mtime with the
  `.vusl`. Do not rely on a visible effect to prove a rebuild.
- `--warnings-as-errors` covers the preprocessor and compiler alike, including an included function
  no program calls (each file holds only what its includers call). Notes about values kept in the
  work area (`'x' does not fit in the VI registers`) are not warnings.
- `--emit-vcl=FILE` writes the generated VCL, to read what a construct became. Read generated
  `.vsm`/VCL as a hypothesis, not evidence (four disassembly theories failed in a row on one bug).
- The EE-side VIF encoders (`gfx::vif`) are constexpr and host-safe; `ember-vif` mirrors them bit
  for bit and host tests decode cooked packets with the C++ decoder.
- Batch limits that follow from the layouts (doom3-bfg-ps2): 88 unique vertices for 3-qword
  layouts, 68 for 4-qword, 40 for skinned batches with a 24-joint palette. The cooker reads the
  program's reflection JSON so batch sizes match each program's buffers.

## dvp-as and linking quirks

- dvp-as's **"operand out of range" warning on a branch is harmless**: offsets are 11 bits and it
  keeps the low bits, which reach the same instruction because VU1 micro memory is exactly 2048
  instructions and the PC wraps.
- dvp-as truncates an immediate that does not fit its field silently (an `iaddi` of -18 assembled
  as +14). oxide mode's `imm` fix rewrites or rejects it; do not bypass it with raw asm.
- `#pragma program(NAME)` (or `#pragma library(NAME, ...)`) emits `NAME_CodeStart`/`NAME_CodeEnd`.
  Declare them at **global scope**: an `extern "C"` inside an anonymous namespace gets internal
  linkage and will not resolve. Use `unsigned int`/SDK `u32` for the symbol type, not `uint32_t`.
  `--gc-sections` keeps `.vutext` only if linked code references the symbols (the program manager
  and the tests do).
- A library's entry table must branch to a local label: dvp-as leaves a branch to a global symbol as
  a relocation ld rejects ("unsupported relocation"). oxide-vusl does this.
- Include `engine/ps2/gfx/vu/program_code.hpp` before a generated header: its
  `VUSL_DECLARE_PROGRAM` declares the symbols and adds `vusl::<name>::code()`, and nothing else
  names `<name>_CodeStart`/`_CodeEnd`.
- Draw code reaches VU1 only through the display list: `vu::ProgramManager::bind` (writes any
  upload, returns the entry for MSCAL), `vu::write_frame_constants` once a frame and
  `vu::write_view_projection` mid-frame (both FLUSHE first), batches unpacked at TOPS. Call
  `vu::ProgramManager::invalidate` after anything else touches micro memory (a device restart,
  crash-test's loop program).
- A library's size sets its address: a clipper that grows past 2048 from its `#pragma library`
  address fails the VU build. Move the address down (programs.cpp asserts the rest still fits).

## Memory layout and VU1 execution rules

- **Size a layout from the program's last write.** VIF1 unpacks the next batch into the other half
  while the program runs, so an overrun lands on the next batch's header. PCSX2 runs the program to
  its end at MSCAL before the next unpack, so **every PCSX2 run is clean** and only a console hangs
  (a particle program overran by its 7 copied tag qwords for weeks; a full batch made the next
  count 0x7FFF). Count header, input, per-element output and any copied tag block.
- **A program that kicks its input half directly must not end before the kick drains.** MSCAL waits
  for the program's E bit, not for PATH1, and the unpack after next overwrites the half under the
  GIF. Kick a **null tag (NLOOP 0, EOP 1)** second: an XGKICK stalls until the previous PATH1
  transfer ends, so the null kick holds the program until the first one is out. A list batch that
  kicks no window still kicks the null tag so its state packets leave the half first.
- A cooked packet ends with `ITOP N` and starts nothing: MSCAL goes in the next tag's VIFcode.
  Keep programs single-exit (no `yield`, no MSCNT entry).
- The two output windows are absolute and alternate across batches through a frame-constant slot;
  the frame setup resets them. Never reopen window A per batch: the window a batch writes first
  must be the one drained by the previous kick's stall.
- **Add `1e-20` to clip w** after the matrix: a clip w of exactly 0 makes the clipper rebuild
  w = 1/Q with Q = 1/0 flushing to zero (no VU denormals), losing the corner's UV. A vertex in the
  eye's plane does it (grid-aligned cameras put whole wall edges there).
- `vf00.w` is 1; it is not an additive base for a zero-based w constant.
- Index entries are u16 qword offsets with ADC in bit 15 (VU1 has no integer multiply or shift).
  XYZ2 is an `ivec3` plus a separate `int16 adc` member; two writes to the same field may be
  reordered, disjoint fields cannot collide.
- **Clipper contract:** a resident clipper library at the top of micro memory called with `jalr`
  keeps programs relocatable. A call costs the caller's registers: values live across it must fit
  the registers the library leaves free, and the rest are saved around the call (the build notes
  "crosses a library call"; read them after adding a call). The value cache forgets memory at a call
  except `uniform` memory. The library may not write its callers' memory. Its output buffers hold the
  true worst case only while a corner is kept exactly when its distance is >= 0: clamp the near
  plane to the documented minimum.
- Per-triangle tests: send a triangle whole when the OR of its corner clip flags is 0, drop it when
  the AND is non-zero (corners sharing a flag are all outside that plane), call the clipper only for
  the rest. In one scene 92% of clipper calls emitted nothing before this test.
- A clip pass can be branch-free per edge (store corner and cut, advance the cursor by computed
  steps); measure against the branching form, since passes inside a loop the compiler copies per mode
  can lose that benefit. A clipper's output capacity is an input contract (gs-renderer.md).
- Flags and Q: clip flags land four cycles after a `clipw`; `adc()`/`clipped()` read them, and the
  compiler requires the `clipw`s to be the last ones in the same block. A Q read after a divide
  needs no padding.
- A cut must interpolate what the GS would have: non-linear per-vertex terms are evaluated at the
  corners before the clipper runs, so cuts lerp finished values.
- Store order through two refs to the same memory needs a `#pragma barrier` between them.
- Variable-output loops must terminate safely and emit only well-formed GIF packets; deliberate
  empty completion tags are fine. VU1 data memory that repeats one output shape throughout means a
  program looped on a corrupt count, wrapping around all 1024 qwords (a 0x7FFF count with no EOP
  anywhere left PATH1 open).

## Writing VUSL for performance

Gains were measured against hand-written VCL on oxide-vcl's cycle model (10-20% fewer cycles).
Measure every rewrite; edits move a dependency-bound schedule by +-30 cycles and some "obvious"
rewrites lose (a run-length window helped one program 4% and cost another 9%).

- **Keep a hot loop one block**: oxide-vcl's `loops` pipelines only single-block loops. Compute
  run lengths outside instead of testing room per vertex.
- **Hold modes in locals before the loop** (`int16 colour_mode`, `bool warped = x != 0`) so
  `unswitch` copies the loop per mode. A `bool` pays its compare once; an `int16` compared inside the
  loop paid an `isub` per triangle.
- Write the triangle out before its clip and cull decisions in the same block as the transform and
  let the slow path take the output back (`cursor -= 3`); the stores fill the transform's empty
  slots. Leave the slow path's test as a flag set per format side, with one `if (slow)` after them;
  `continue` out of format sides stops `unswitch`.
- Test a sign with a float compare against -1/16 (`d <= -0.0625`) rather than a clamp/FTOI/`mtir`
  chain (about 4 cycles against 17).
- Do not hoist a constant across the loop (one more VF register live cost the keyframe path 5%); a
  literal costs a `loi` where used. Open the first window through a constant offset from XTOP, not a
  ref held in the work area.
- Drop a triangle whose corners share a clip flag before the clipper (about 250 VU1 cycles saved per
  rejected triangle).
- Inlining the clipper into every program costs instructions the swap region cannot spare (one
  program went to 1,520 instructions without the library).

## Cost measurement and debugging

- **PCSX2 shows nothing of VU1 timing** (the EE never waits on VU1 there; openvcl vs oxide-vcl
  matched within 0.6% in PCSX2 while GsWait fell 3.7 to 1.4 ms on a console). Judge VU changes by
  cycle counts (oxide-vcl's model, `ember-prof` fits over frame logs) or on a console via the GPU
  sampler (performance.md).
- Readout channel: paint a value into the vertex colour and read the grey level on screen. A value
  that saturates the blend hides what is behind it.
- Byte dump: store the value to a scratch qword nothing else writes (a free qword in the frame
  block), then print it from the EE with a debug-only VU1 data-memory dump, gated to every N
  frames. A probe inside a function lands in every inlined call; check the shape of the data
  before trusting a sample. The hang report dumps `D1_CHCR`, `VIF1_STAT`, `GIF_STAT`, `CSR` and
  VU1 data memory.
- To exercise the hang report, provoke a real hang: emit a DIRECT block whose GIF tag promises
  more than it carries (the registers of a zero timeout show a finished DMA). PCSX2 wedges like
  hardware here, but reads the GIF tag registers and VPU-STAT as 0.
- Inspect the final VU image (instruction count vs micro memory budget, relocations) after changes;
  compiler barriers and hardware hazard fences are different things. EE objects `static_assert`
  that every program fits micro memory.

## VU0 macro-mode inline asm (GCC 15)

- Syntax: `$vf4`/`$ACC` register prefixes and **no** `.xyzw` dest suffix (`vmulax $ACC, $vf5, $vf1`).
  See the `__GNUC__ > 3` branch of ps2sdk `ee/math3d/src/math3d.c`.
- GAS inserts a `nop` between `mfc1` and a reader of its GPR: put independent work there.
- Passing a float as `"r"(bits_to_u32(t))` makes GCC `mfc1` right after the `div.s` and stall for
  the whole divide. Pass `"f"(t)` and `mfc1` inside the asm after the loads.
- One lerp-style asm per qword serializes on FMAC latency. Fuse N qwords into one block so the
  subtracts issue back to back; results stay bit-identical.
- VU0 asm has no host fallback. Every routine is proven by an on-target test against a scalar
  reference before it replaces scalar code, and the test stays after any edit to an asm block or
  constraint list (recipe in performance.md; Ember's are `engine/tests/unit/math/vu0_tests.cpp`
  against `engine/math/reference.hpp`). VU0 and the EE FPU do not round alike even in the same
  operation order: compare arithmetic in ulps of the terms' magnitude, verdicts exactly. Matrices are row-major with row vectors (D-4) so the
  ported asm needs no change.
