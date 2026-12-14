---
paths:
  - "engine/ps2/**"
  - "engine/profile/**"
  - "tools/crates/ember-prof/**"
---

# Performance: measuring and proving

Targets: 60 fps NTSC (16.67 ms), 50 fps PAL (20 ms). Stage budgets are in
docs/architecture/budgets.md; the profiler and frame-log design are in
docs/architecture/core.md section 7. Code generation facts for the EE are in cpp-style.md.

## Measurement doctrine

- **Measure on hardware; PCSX2 is a regression gate.** It charges roughly per EE instruction
  (~2.5-3 cycles each), so only a net instruction-count cut shows up: an MMI change swapping 5 memory
  ops for 1 extra instruction measured +3.1% slower in PCSX2 and was reverted though it should win on
  hardware. It has no EE cache (cache-locality work reads as zero; do not conclude it is worthless),
  no GS-internal cost (CLUT loads, fill rate, texture cache, overdraw are free: for GS-side changes
  promise "no regression", never a measurable win), and no VU1 schedule (the EE never waits on VU1 there).
- Count memory operations, not instructions (cpp-style.md). Static counts understate loops: check loop
  bodies by hand.
- Attribute EE preparation, transfer/completion and presentation separately. Time inside a draw call
  includes packet construction and any waits reached there; it is not a VU or GS timer. Nested scopes
  are nested, not additive; independent maxima are not one real frame; window averages hide sustained
  dense segments, so add bounded per-frame records around missed budgets.
- Quote per-item ratios (per triangle, per batch) rather than the EE mean; run-to-run spread on the
  EE mean is about +-2%. Code layout alone shifts stages by 1-2 us: attribute a delta under ~2% only
  against a same-build re-run, or a variant with the same section sizes.
- Hold camera route, geometry, layers, display mode and instrumentation fixed for an isolated
  comparison; changing content density changes the workload. Short comparisons test a bounded
  candidate; long runs address drift and rare failures. No average establishes a frame-time ceiling.
- Changing EE time per frame also changes event counts in time-driven content (particles, lerps), not
  only timings. Two runs of one ELF match row for row; differing counts alone do not mean behaviour
  changed.
- Reset or re-arm collection at the intended phase (a PC histogram that includes loading makes a
  one-time builder look hot). Resolve samples against the matching unstripped ELF; check bucket
  boundaries before blaming a function.
- Missing telemetry is not zero work. Record which scopes were enabled, include collector cost in
  whole-frame comparisons, and verify a repair without the perturbation that first hid the problem.
- Telemetry has cost and ownership: capture compact records into bounded owned storage and format
  away from the hot path. Per-line file logging on a console cost ~23 ms/line over USB; the log
  file now batches through an Appender (system.md §1.2), but its flushes still share the IOP with
  the loader, so record whether `--log-file` was on with each capture. Do not make rendering wait
  for diagnostic output.

## Frame log and profiler (`ember::profile`)

- `FrameLog` (`--frame-log user/frames.eflg`, core.md §7.3) copies each frame's markers and
  counters into binary rows and lets the BackgroundWriter flush them, so capture neither formats
  text on the EE nor stalls a frame on the file (quake2-ps2's 64-frame dumps did both). Each row
  flags a flush started, the writer busy and a loader busy, so a suspect frame can be checked
  against them; a `Lost` record means both buffers were taken (raise `--frame-log-kib`). Markers
  (`EMBER_PROFILE_SCOPE`) are stripped when `EMBER_ENABLE_PROFILER` is 0. New timing
  code goes behind the instrumentation defines with no-op stubs where callers would need `#if`, so
  Profile keeps it and Release drops it.
- Time spans with `time::cycles()` (COP0 Count on the PS2: one instruction, 3.4 ns, wraps every
  14.6 s) and wall time with `time::now()` (T2: 1.74 µs steps). Sum u32 span deltas into u64
  totals rather than extending Count. Convert to microseconds only when reporting.
- `FrameProfiler` (core.md §7.2) records `EMBER_PROFILE_SCOPE` markers per frame and keeps the slowest
  frame; the game loop logs its report at exit in Debug and Profile. Its markers are nested, not
  additive (a parent includes its children). Call `reset_stats()` at the phase to measure.
- `ember-prof` analyses logs (per-stage timings, comparisons between runs, VU cost fits). Fit a stage's
  column against counters by least squares to price a cost (it found a per-eviction cost at R^2 0.989
  and priced per-vertex, per-list-entry and per-clipper-call VU1 cycles from one console capture).
  The counts and the timing must come from the same program build. Stalls at a fixed interval point at
  a periodic call (a 250 ms keyboard poll waiting on a loader read).
- Pipeline frames: the kick for frame N+1 (`dl kick` scope; `dl gpu wait us` counter) waits for
  chain N (what the EE did not cover) and
  the vsync that shows N (`vsync_us`). Pair a pipelined log with a serial one of the same build and
  deterministic input to tell a chain-bound frame from an EE-bound one.
- The **GPU sampler** (`profile::GpuSampler`) splits wait time into VU, GS, DIRECT, VIF and tail from
  `VPU-STAT`, `VIF1_STAT`, `GIF_STAT` and `D1_CHCR`, sampled while the EE waits. It sees whole chains
  only with serial frames; a no-fill mode (scissor every pass to one pixel) minus serial gives the GS's
  pixel work. The split is meaningful on a console only: PCSX2 finishes VU1 at once and charges
  nearly everything to VIF. VU-side counters read from VU memory are exact in PCSX2.
- Capturing on a console: stdout is off there (nothing reads it), so the frame log's file is the
  capture; `ember-prof summary`/`csv` read it on the host.
- Copy captures out of the build tree before the next run overwrites them; baselines are local and
  untracked.

## Codegen A/B (no tree edits)

- Baseline: build Release, snapshot the objects to the scratchpad. Take the exact compile line from
  `make -n`/`ninja -t commands` for the object. Per-object `-Os` sets mean one ad-hoc `-O` level for
  every object shows spurious diffs: always build a **control** set with unmodified headers first and
  require zero diffs.
- Shadow a header by putting the modified copy earlier on the include path. To find every copy/assign
  site of a type, delete its `operator=` in the shadow and compile with `-fmax-errors=0`.
- Compare per function (instructions, loads, stores, lq/sq), normalizing branch targets.

## Proving an EE/VU0 asm rewrite on target (~6 s)

All in the scratchpad; nothing is added to the repository.
- The test includes the real header plus the previous versions of the changed functions inside
  `namespace ref { ... }` (qualify ref-internal calls; ADL on shared argument types makes them
  ambiguous).
- Deterministic xorshift inputs, `memcmp` every output byte, print `Tag: PASS/FAIL`. Call
  `SifInitRpc(0)` before `printf`, then `SleepThread()`.
- Build with the release flags and link the minimal set:
  `mips64r5900el-ps2-elf-g++ -T$PS2SDK/ee/startup/linkfile -O3 -o t.elf t.o ... -L$PS2SDK/ee/lib
  -Wl,-zmax-page-size=128 -lkernel` (plus `-lgraph -ldma` if needed).
- Run `PCSX2 -batch -elf t.elf -logfile <path>` and wait for the verdict (or `TLB Miss|EXCEPTION`) with
  a deadline, then stop **the process you started** with SIGINT, since `SleepThread` never exits (see
  testing.md for the PCSX2 rules). Do not edit the user's settings.
- The same harness measured an NTSC field as 9609.6 T2 ticks = 59.94 Hz.

## Console-visible costs to remember

- GS fill measured about 2.8-3.0 ns per pixel (0.81 ms for 640x448 at one pass); a pass's setup is
  about 0.55 ms. At 720p/1080i every strip pass repeats the whole chain's VU1 work unless per-strip
  culling skips batches; late passes tear their strip and must never stall (gs-renderer.md).
- Emergency chain drains (a frame whose chain outgrows its ring) cost ~8.6 ms on hardware; size
  rings from measured peak chain size.
- Hardware EE work was 1.56x PCSX2's on one console capture; USB reads run in 8-32 KB commands, ~250
  KiB/s on one stick versus ~700 KiB/s from HDD in 8.4 KB reads, so gather reads (iop.md).
- Keep measurement-affecting config (vsync mode, pipelining, display profile, log file) recorded with
  each capture; start each comparison from the same config and restore any config a run rewrites.
