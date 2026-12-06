---
paths:
  - "engine/tests/**"
  - "engine/test/**"
  - "cmake/EmberTests.cmake"
  - "tools/crates/ember-run/**"
  - ".github/**"
---

# Testing: framework, PCSX2 sessions, hardware doctrine

Framework design is in docs/architecture/debug-and-testing.md sections 3-5. Measurement and codegen
proofs are in performance.md.

## Test framework expectations

- Tests are `EMBER_TEST(suite, name)` bodies using `EMBER_CHECK`, `EMBER_CHECK_EQ`, `EMBER_CHECK_NEAR`
  and `EMBER_REQUIRE`. There are no exceptions: `EMBER_CHECK` records and continues,
  `EMBER_REQUIRE(cond)` returns from the test body (use it after an `init()` the rest depends on).
- Unit tests live in `engine/tests/unit/` mirroring the module layout, and **the same sources build
  for host and target**. Smoketests (`EMBER_SMOKETEST`) are in `engine/tests/smoke/`.
- Registration is by static objects on an intrusive list; test executables link their objects
  whole-archive (`ember_add_test_executable`) or the linker drops registrations and tests silently
  vanish. A run with zero tests is a failure, not a pass.
- Output contract (`ember-run` parses it from stdout on PC, PCSX2's log, or ps2client):
  `[EMBER-TEST] PASS Suite.Name`, `[EMBER-TEST] FAIL Suite.Name (file:line: detail)`, and the final
  `EMBER_TESTS_DONE passed=N failed=M`. Keep the markers byte-exact; never print them from non-test code.
- **Ledger check:** the runner snapshots `mem::ledger_snapshot()` before and after every test and
  fails it (naming the tag) if any ledger changed (`mem::ledgers_equal`). Smoketests unload the
  scene and assert `ledgers_at_baseline()`. Do not "fix" a leak failure by excluding a tag; fix
  the owner. Warm lazily-created persistent state before the snapshot.
- A pass requires: the matching run identity (same ELF/symbols), every required marker, the
  `EMBER_TESTS_DONE` line with `failed=0`, and a clean process. A crash, TLB/bus error, an unrelated
  first fatal, watchdog expiry or nonzero emulator exit fails the run **even if PASS was printed**.
  Negative cases require their specific first fatal. Count markers from one stream (PCSX2 mirrors IOP
  lines into both stdout and its log) while checking both for crashes.
- Expected-fatal probes of render-time checks run only in assert builds (Debug); Profile/Release have
  no asserts (D-13) but load-time `EMBER_VERIFY` failures must still fire there.
- Float tests use `EMBER_CHECK_NEAR`/tolerances. Golden values for float math come from **target**
  runs: the EE truncates, has no NaN/Inf, and folds constexpr floats under host rounding
  (ps2-platform.md). Host math harnesses emulate the EE FPU (`1/sqrt(0)` is FLT_MAX).
- Determinism for smoketests: fixed gameplay tick, seeded RNG, `assets::Mode::BlockingAtFence` so
  streaming timing cannot change gameplay. Replays (`.einp`) are deterministic per platform, not
  across platforms. A changed EE time per frame changes event counts, not only timings; compare per
  item rather than concluding behaviour changed.
- Reference images are per platform. PS2 references come from PCSX2's software renderer or hardware
  captures. Compare whole captures with a tolerance and a stated pixel model (PSMCT16 stores five
  bits per channel: allow eight levels; PSMCT32 within two); point checks miss what lies between
  points (a whole-capture comparison found culled geometry every point check passed).
- Allocation behaviour under test goes through `::operator new` or volatile function pointers:
  GCC deletes a plain `new`/`delete` or `malloc`/`free` pair (a PS2 heap test passed vacuously
  until it did). Heap-internal checks are tested through `mem::Allocator`'s fault handler, which
  records instead of stopping.
- Prove a test can fail: seed defects into a copy of the code under test (off-by-ones, over-long
  memmove, wrong tap, 32-bit overflow) and confirm the harness catches them.

## Host builds, ASan and UBSan

- `pc-asan` (clang, `-O1`, ASan + UBSan) runs all unit tests and smoketests on every push; PC
  debug/release run unit tests on Windows, macOS and Linux. Host tests check runtime logic only;
  the PS2 compile (`ps2-*` presets) stays the compile check (ps2sdk headers differ and GCC-only
  warnings are missed on Clang).
- `pc-coverage` measures core's line coverage (debug-and-testing.md §5.1, D-43); new core code keeps it
  at 90% or more. Read the HTML for the uncovered lines and test the behaviour behind them, not
  the figure.
- **Constant operands fold at compile time**: a `constexpr` math call with literal operands is
  evaluated by the compiler (under host rounding, on the EE too), so the check never runs target
  arithmetic and coverage shows the lines unrun. Pass operands through `math_tests::opaque()`.
- **ASan cannot see an overrun that stays inside one object** (a member array reading into the next
  member). Heap-allocate the object under test so writes past its end hit the redzone, poison what
  must not be read (`ASAN_POISON_MEMORY_REGION`, unpoison after the call), give outputs exact-size
  heap buffers with canaries.
- Code with EE/VU0 inline asm cannot run on the host: prove it with the target test-ELF recipe in
  performance.md.
- Linux file names are case-sensitive and macOS APFS is not: a wrong-case include builds locally and
  fails Linux CI.

## Running PCSX2 (regression gate)

- Command: `PCSX2 -batch -elf <elf> -logfile <path>`. `host:` maps to the ELF's directory; EE
  stdout comes through IOP fio, so the log is the test's output stream.
- `-gameargs "--frames 300"` passes arguments to the ELF, with no program name first
  (`argv[0]` is `--frames`; the engine's parser scans from `argv[0]`). After the game ends PCSX2
  keeps running: `ember-run run x.elf -- --frames 300` passes the arguments this way and stops its
  session at `Goodbye (exit code N)`. The unit-test runner takes `--filter X` the same way.
- **Never modify the user's emulator settings.** The run needs `[EmuCore] HostFs = true`,
  `[Logging] EnableIOPConsole = true` and `EnableFileLogging = true` already set in the user's
  `PCSX2.ini`; verify them read-only and stop with a clear message if they are not. PCSX2 rewrites the
  file on exit, so never edit it from the harness, and do not toggle ini flags (renderer, EE cache,
  `ExtraMemory`, memory-card slots) yourself: ask the user to change them.
- **Stop a run with SIGINT** (the runner's own process only) at completion, timeout or the first FATAL
  line. **Never kill, signal or reuse another PCSX2 session**: the user may be at the machine with
  their own run up. Do not relaunch after the user closes a run without a reason. If a PCSX2 you did not
  start is running, do not start one; tell the user.
- **Run emulator tests sequentially**, one PCSX2 at a time, with a bounded timeout. Say so before a
  long session.
- Closing the PCSX2 window ends the VM with status 0: an interrupted run, not a target fault. PCSX2
  once trapped with host SIGILL while handling SIGINT after a clean shutdown (a Qt/malloc lock fault):
  keep strict exit checks and triage before retrying; completion markers cannot turn a crashed process
  into a pass.
- Every launch overwrites the default emulog; use `-logfile` and copy artefacts per run. A quitting game
  can rewrite the user's memory card image: tests must not write saves to the PCSX2 card (use `host:`
  save roots), and never touch the user's card or cards shared with other projects.
- Start hand-run emulators at normal priority: zsh runs `&` jobs at nice 5 and with other work on the
  cores PCSX2 crawls (104 s to start an ELF vs 2 s). Run ELFs from a short path; one run died in the
  kernel before `main` from a very long scratch path.
- The agent cannot screenshot PCSX2 or send it keystrokes, but the engine can screenshot itself
  (`gs::Device::capture`, `capture.screenshot` on the debug link) from VRAM; Read the converted PNG.
  Anything outside what the engine draws (BIOS, emulator UI, memory card browser) needs the user's eyes.
- Inspect captures as well as logs. Back up and restore any config files a scripted run rewrites.
- The console boot's IOP side runs in PCSX2 with `--boot-profile usb|hdd|disc`
  (`ember-run run x.elf -- --boot-profile usb --frames 120`): it resets the IOP and starts the
  drivers, and logging survives the reset. With no DEV9 in PCSX2 `hdd` falls through to USB.
  Finding data on a drive has no HostFs gate: run it by hand on an emulated USB or HDD image. A PCSX2 disc-image boot loads the ROM's CDVDMAN and sets `host:` to the
  image's directory.

## Crash triage

- Resolve addresses against the **same build's unstripped ELF** (`addr2line`, or `ember-run`'s
  symbolizer on the log). Debug builds log a call stack after every fatal error and CPU exception and
  halt on the crash screen; the runner stops the emulator at the FATAL line. On a console the log file
  is the only report: fatal reports are written even with logging off.
- **Known flake, never engine code:** one to three `TLB Miss, pc=<same> addr=0x10|0x18` lines in
  `_request_end` (ps2sdk `sifrpc.c`, `SIF_CMD_RPC_END`) during `host:` file IO, or a wild `pc` below
  `.text` (e.g. `pc=0x82000 addr=0x0`). One HostFs RPC completed twice under PCSX2's faked IOP;
  the renderer cannot cause it. **Re-run before investigating**; a capture from a run that logged it is
  still valid. Across three identical runs one died, one was clean and one logged it and finished. Its
  `pc` moves per build, so resolve against the same ELF's disassembly.
- A null load/store in PCSX2 logs `TLB Miss ... [store]` and skips the access without an exception;
  use `teq $zero, $zero` to test an exception path (ps2-platform.md).
- PCSX2 `-batch` quits 30-90 s after a game quits (an `# Restart.` line, not `# Restart Without Memory
  Clear.`, which every boot logs): match the line exactly if you rely on it.

## What each kind of validation proves

- **PCSX2 is a regression gate only.** It does not model the EE data cache, GS-internal cost or VU1
  timing, VU double-buffer overruns, display-register/magnification and DX/DY, GS ST precision,
  real trilinear banding, 1x1 bilinear fetch artefacts, IOP boot from USB/HDD/disc, or I/O and FPU
  latency. EE work was 1.56x slower on hardware than PCSX2 suggested. Captures prove function, not
  timing or coherency.
- **Hardware is required** for milestone gates, frame-time gates, video modes, texture precision and
  filtering, DMA coherency, VU memory layout, hi-res strips and standalone boot. Test standalone boot
  separately from ps2link (ps2link leaves a friendlier IOP and can mask missing reset/patches).
  Run hardware with component/HDMI cables for digital modes (composite shows none of 480p/720p/1080i).
- PCSX2's hardware renderer caches render targets by address and format and can return stale ones
  (especially after VRAM was reused in another format). If a capture looks wrong only then, ask the user
  to rerun with the software renderer before suspecting the target. For colour/palette corruption,
  compare both renderers: if both agree on the wrong output, suspect data, alignment or CLUT binding.
- Keep claims separate: a host model proves formulas, a build proves compilation and link, a PCSX2 pass
  proves function under that emulator, a hardware run proves that hardware, one run proves one input
  and executable. Preserve the executable, settings and input that produced a result; a later source
  tree is a different candidate. A successful build, image, average or soak each establish different
  things. Do not publish speculation as proven.
- When something "disappears", first prove the object exists at that instant (simulation, submission)
  before debugging clipping or draw state. When a flash is confined to the GS margins, it is display
  state (BGCOLOR), not framebuffer contents.
- When bisecting performance, bisect by pass first: the GS is often state-bound, not vertex-bound.
