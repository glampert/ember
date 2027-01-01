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
- **The user's emulator settings come back as they were.** The run needs `[EmuCore] HostFs = true`,
  `[Logging] EnableIOPConsole = true` and `EnableFileLogging = true` already set in the user's
  `PCSX2.ini`; verify them read-only and stop with a clear message if they are not. `ember-run`
  never edits the file. A test session that needs other settings (attaching a drive image) may
  edit `PCSX2.ini` (macOS: `~/Library/Application Support/PCSX2/inis/`) only this way:
  1. with no PCSX2 running at all, the user's included: PCSX2 rewrites the file on exit;
  2. after a backup next to it (`PCSX2.ini.ember-backup-<time>`), checked with `cmp`;
  3. changing only the keys the test needs, and showing the diff;
  4. restoring the backup (and checking it with `cmp`) once the last run's PCSX2 has exited, even
     when a run failed, and saying so.
  Renderer, EE cache and `ExtraMemory` settings stay the user's call: ask. Memory card tests use
  scratch cards only (below).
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
  can rewrite the user's memory card image: never write to the user's cards or cards shared with other
  projects. **Card tests run on scratch cards**:
  - `scripts/make_memcard.py -o build/pcsx2-memcards/ember-card-N.ps2 -f` makes a blank 8 MB card;
  - under the ini procedure above, set `[Folders] MemoryCards` to the absolute
    `build/pcsx2-memcards` (PCSX2 accepts it), `[MemoryCards] SlotN_Filename = ember-card-N.ps2`,
    and `SlotN_Enable` per run (both off is "no cards");
  - `samples/save-test --format` formats only blank cards and marks them
    (`EMBER-SAVETEST/scratch.txt`); it and the unit tests' `--card-tests` write only to marked cards;
  - the matrix: no cards, slot 1, slot 2, both (each formatted from blank), `--verify-only` on the
    same cards in a new session, a disc boot (`--expect-file no`), `ember-unit-tests --card-tests`.
  Every ember-run run has its own `host:` folder, so only cards keep saves between runs. Plain unit
  test runs probe cards read-only and never write them.
- **Input record → replay** (D-53, the M2 gate): `replay-test --synthetic-input 7 --record-input
  user/replay.einp --frames 600`, then `--play-input user/replay.einp` must log `input replay: PASS
  (600 of 600 frames, 600 hashes matched)`, and with `--replay-perturb 300` `FAIL at frame 300`
  (exit code 1). In PCSX2 each run has its own `host:` folder: bring the recording along with
  `ember-run run x.elf --stage <run1>/replay.einp -- --play-input user/replay.einp`. On PC `user/`
  is the per-user folder, so it persists. Hashes are per platform.
- **Pads and keyboard** (`samples/input-test`): the user's PCSX2 binds pad 1 to a host gamepad and
  has `[USB1] Type = hidkbd` (the host keyboard passed through; PCSX2's own hotkeys such as Esc,
  Space, Tab and the F-keys reach PCSX2 first). A second pad is `[Pad2] Type = DualShock2` under the
  ini procedure above. The agent can check detection (both ports ready, motors, the keyboard driver
  up) but not presses: the user presses buttons and keys and watches the log and colours.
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
  With no drive attached, fs polls `mass0-9:` for 10 s, warns that it found no data root and the
  game runs on (no probe). `--boot-profile disc` with no image waits 10 s for a disc, warns and
  runs on.
- **Disc boots** need no settings change: `scripts/make_iso.py --boot x.elf [items]` builds
  `build/ember-disc.iso`, and `ember-run run build/ember-disc.iso` boots it as a disc
  (`-batch -fastboot -logfile ... -- image`), as a console boots SYSTEM.CNF. The image is copied
  into a run folder of its own (`build/runs/`), since PCSX2 loads the ROM's CDVDMAN/CDVDFSV and
  points `host:` at the image's folder. `-gameargs` replaces the `cdrom0:` launch path in argv[0],
  so ember-run adds `--boot-profile disc` when it passes arguments (`-- --frames 120`). On a disc
  `user/` is not mounted: the log file is off (stdout only), and fs-soak reads a
  `data/fs-soak.bin` of the right size in place (copy a PC run's `user/fs-soak.bin` into the
  image). PCSX2 reports a small image as a PS2 CD and times the drive: fs-soak's 128 MiB of
  random reads ran at ~376 KiB/s from a 67 MiB image (2,908 seeks), against ~4.8 MB/s from the
  emulated HDD and ~160 KiB/s from the emulated USB drive.
- **Finding data on a drive** needs an emulated one, attached in `PCSX2.ini` under the backup
  rule above: USB is `[USB2] Type = Msd` with `Msd_ImagePathMsd` naming a raw MBR/FAT32
  image; HDD is DEV9 (`[DEV9/Hdd] HddEnable`, `HddFile`) with an APA/PFS image.
  `scripts/make_usb_image.py` (macOS, hdiutil) and `scripts/make_hdd_image.py` (pfsshell, in
  `$PS2DEV/bin`) build `build/ember-{usb,hdd}.img` from a preset's ELFs plus an
  `ember-probe.txt` marker. Run with `--boot-profile usb` or `hdd` and
  `--data-probe ember-probe.txt`: HostFs may stay on, since the profile decides where fs looks.
  Without a probe the HDD search takes the first PFS partition that opens (`__net`), and a probe
  miss on `host:` proves the fatal report (`--data-probe no-such-file`).
- **The loader soak** is `samples/fs-soak` (`-- --file-mib 64 --read-mib 256`; `--read-mib 1024`
  for the M2 gate): it writes or reuses a pattern file under `user/`, keeps eight plain and
  gathered reads in flight at mixed priorities, checks every byte, and ends with
  `fs-soak: PASS`/`FAIL` and its throughput, logging progress every 15 s. On `host:` it proves
  function only: PCSX2's HostFs has none of a drive's latency, and no data cache to catch a loader
  destination's coherency. PCSX2's emulated USB moves ~155 KiB/s (64 MiB written in 424 s), so
  drive-image soaks use `--read-mib 128`; the 1 GiB gate soak is for hardware.
  `--log-lines N` logs N lines a frame inside a `log lines` scope: with `--log-file --frame-log
  user/soak.eflg` it measures what logging costs main and the loader (D-54 has PCSX2's numbers).
- **Frame logs** (core.md §7.3): `ember-run run x.elf -- --frame-log user/frames.eflg` (Debug or
  Profile), then `tools/target/debug/ember-prof summary <run>/frames.eflg` (or `csv`). The file
  lands in the run's folder in PCSX2 and in the per-user folder on PC. A summary without "complete:
  End record" is a capture that was cut short.
- The fs unit tests write under `user/fs-tests/` (the runner's `user/` is the ELF's folder, so
  `host:` in PCSX2) and remove what they made. The runner takes `--boot-profile` and
  `--data-probe` as games do, so `-- --boot-profile usb --data-probe ember-probe.txt --filter Fs.`
  runs them on the FAT image (and `hdd` on PFS), where close results and flush differ from `host:`.
- **Display modes and captures** (rendering.md §1.1, the M3 gate): `ember-run run
  display-test.elf -- --cycle 60 --verify` steps through all 27 display modes (NTSC/PAL FIELD and
  FRAME, 480p; 32/32, 32/16 and 16/16 with Z16 and Z32; then 720p and 1080i, 16/16 without depth,
  D-72), reads each back from VRAM and compares the
  whole capture with the pattern it drew (16-bit buffers within 12 levels for 5-bit channels plus
  dither, 32-bit within 3; pixels on a rectangle's edge may match either side). It logs
  `display-test: <mode> PASS|FAIL`, then `display-test: PASS (27 of 27 modes)`, and exits 1 on a
  failure, writing the failing capture to `user/captures/display-test-<n>.png`. The PC draws each
  mode at its canvas size (448, 512 or 480 lines; 1280x720, 1920x1024) with its depth format, in
  32-bit colour, and checks all 27 (D-57). Under PCSX2's **hardware** renderer 16/16 NTSC FRAME and
  16/16 480p fail from rows 192 and 448 (the last, half-filled PSMCT16 page row reads back stale
  VRAM from an earlier mode, whatever the band size, hold length or clears), and 720p reads rows
  512-575 black (pages 160-179, the previous mode's depth buffer: a target cached in another
  format); with the software renderer (`[EmuCore/GS] Renderer = 13`, under the ini rule) all 27
  pass. 1080i's capture is its 1920x512 field. A capture proves the buffer, not
  DISPLAY's position, magnification or the flicker filter: those, the splash and mode switches
  without garbage need eyes, and 480p a console.
- **Captures in any game:** `-- --capture 60,120` writes `user/captures/capture-60.png` (PS2: VRAM; PC: the
  render target, at the drawing size: 640x448 by default whatever the window, `--pc-resolution
  window|<W>x<H>` for others), `--capture-splash` the splash (both platforms). Read them with the
  image reader. PCSX2's hardware renderer can return stale targets:
  if a capture looks wrong only there, ask for a software-renderer run.
- **The splash:** `--splash-ms 3000` holds it 3 s (shown before the IOP boots, D-56).
- **Textures** (D-61): `Vram.*` tests the footprints, the allocator, `UsePlan` and the texture
  cache's commits, binds, repacks, overflows, mid-frame Belady evictions and upload chains on both
  platforms (a memcpy drain). `Textures.*` draws through `renderer::Renderer` on both (the PC
  headless, skipping without a device) and probes captures: nearest/bilinear, Repeat/Clamp, a
  palette updated between frames, bilinear after the lookup, more textures than 32/32's VRAM.
  `samples/texture-test --verify` compares a whole frame with a CPU model of the GS's texel mapping
  on both platforms; its frame log carries the cache's counters (`tex uploads`, `tex evictions`,
  `tex pass evictions`, `tex repacks`, `tex overflows`, `tex fallbacks`). PCSX2 has no D-cache, so
  the REF'd pixels' write-back at creation is a console check.
- **Text and frame stats** (R2, D-62): `Font.*` checks the baked debug font against
  `ter-u16b.bdf`'s rows (bit order, the shadow's offset) and `Canvas::text`'s sprites (positions,
  scale, uv and its 1/16-texel inset, newlines, `?`); `FrameClock.*` the stats' means and window;
  `Textures.TextDrawsGlyphs` probes glyph, shadow and transparent pixels on both platforms,
  including an 'S' at scale 2 whose last column would show the next cell's 'T' without the inset.
  texture-test's model covers two text lines. `samples/font-test` shows the debug font over flat
  and busy backgrounds for eyes (FRAME mode halves 16-line text: judge it on a TV); `--stats` draws
  the overlay in any game.
- **3D** (R3, D-63): `Lighting.*` tests the reference formula and the lights moved into model
  space; `StaticMeshBuilder.*` the cube grid; `StaticLitBatches.*` (host) a mesh's batches, the
  draw header and the pass blocks against hand-assembled registers; `Vram.BindKeepsThePinnedTexture`
  the cache's pins. `Scene.*` draws through `renderer::Renderer` on both platforms and probes
  captures: a lit quad against the reference, depth either order, each `PassBlend`, a second pass
  landing only on the first, the canvas over 3D, three two-texture draws past 32/32's texture
  VRAM. `samples/lit-cube --verify` probes the face centres of a spinning cube at frame 30 on
  both platforms (PS2 4:3, so its picture is wider than the PC's square-pixel one); `--no-glow`
  drops its second pass (the animated rings) to look at the lighting alone.
- **Materials** (R4, D-64, D-71): `cargo test -p ember-tex` runs the baker's unit tests, an `.emat`
  round trip and the golden `fixture.emat` of 8×8 fixtures (`tests/data/`; rewrite with
  `EMBER_BLESS=1` only for an explained change). `SurfaceFiles.*` reads bump-cube's bricks cooked at
  128 into the unit tests' `surfaces.epk` (maps, CLUT, unit normals, every parser check reached by
  one damaged field). `samples/material-test --verify` draws bump-cube's three cooked materials
  (colour and normal maps, 1:1) and compares every pixel with the data decoded from the cooked
  memory images (`assets::decode_texture_level`) on both platforms: it proves the GPU draws the
  data, the golden proves the data. Pass `--verify` alone: the loop's own `--capture` at the same frame
  replaces the sample's request.
- **Per-texel lighting and smoketests** (R5, D-65): `PaletteLighting.*` tests the relief ratio
  (the face's own normal exactly 0x80, the clamp, the ambient ratio), the highlight and the
  lights moved into a face's tangent space; `StaticMeshBuilder.CubeFace*` the per-face meshes and
  frames; `Image.Decodes*`, `RefusesCorruptPngs` and `ComparesWithATolerance` the reference reader
  and the comparison. `samples/bump-cube --smoketest` pins NTSC FIELD 32/32 + Z16, hides the frame
  times and compares frames 60 (Bump), 120 (Flat) and 180 (Light only) whole with
  `samples/bump-cube/references/{pc,ps2}/` (within 4 a channel, 0.1% of pixels, none over 64),
  logging `bump-cube: smoketest PASS|FAIL`; a failure writes the capture and a diff picture to
  `user/captures/`, and a missing reference fails. Reruns match exactly on both platforms. The PS2
  references are the user's PCSX2 (hardware renderer, 1x): a renderer change there can move them.
  **Blessing** replaces references: `ember-run run <exe> --bless samples/bump-cube/references/<pc|ps2>`
  (it adds `--smoketest --bless`; a PC run gets a run folder through `--user-root`), then look at
  every new picture and say why it changed in the commit. ember-run stages `<bin>/references/<stem>/`
  into every PCSX2 run. The PS2 references were blessed again after the sprite clip (f883f3a),
  which moves a glow crossing the canvas edge by up to 2 levels.
- **Assets** (M4 A2, D-68): `cargo test -p ember-pack -p ember-cook` (the package builder and
  reader, the golden `fixture.epk`, manifests, the cook cache, determinism). The unit tests mount
  packages the build cooks from `engine/tests/data/assets/` (`a.epk`, `b.epk`, staged into PCSX2
  runs by ember-run): `ReadPlan.*` (gather limits), `Package.*` (mounting, damaged headers and
  TOCs refused, the header's hash redone so each check is reached), `AssetManager.*` (loads,
  one gathered read of three entries, inflating under a budget, BlockingAtFence, references,
  failures, mount order, unmounting). A test that waits on loads sleeps between updates: on the EE
  a spinning main thread starves the loader. `samples/asset-test --verify [--blocking]` loads a
  package of JSON, two deflated text blobs and a raw megabyte JPEG and checks each blob's size and
  FNV-1a 32 against config.json and the reads made (one gathered read of 3, one plain). Its text
  blobs' hashes assume LF checkouts. **Rebuild ember-run** (`cargo build`) after changing it:
  `cargo test` does not rebuild `tools/target/debug/ember-run`.
- **Cooked textures** (M4 A3.2-A3.3, D-69, D-70): `cargo test -p ember-tex -p ember-cook` (levels,
  layouts, fallbacks, formats, the CLUT's CSM1 order, determinism; texture kinds, multi-entry
  cooks and the cache). `Etex.*` reads textures.epk's four (`engine/tests/data/assets/textures/`:
  Indexed8 with mips and a fallback, Indexed4, Rgba5551, Rgba32) and reaches every check with one
  damaged field. On both platforms `Textures.Cooked*` compares every pixel of an Indexed8
  texture's levels 0-3 drawn at their LOD (sprites at 1, 2, 4 and 8 texels a pixel) with the level
  decoded from its memory image, the texture placed after another so its levels relocate (a
  seeded MIPTBP-without-placement defect failed it in PCSX2), the other formats at their levels,
  the fallback held with its texture, a cooked CLUT against `create_palette`, a cooked material and
  displacement. `Vram.CookedUploadSendsEachRect` checks the upload chain. `TextureLod.*` checks K
  against `perspective()`. Mesh draws with mips are tested at the register level only
  (`StaticLitBatches.*`). Console checks still open: the GS's 5-to-8-bit expansion, mip selection
  and trilinear banding, ST precision with mips, the cooked files' D-cache write-back before their
  REFs, upload times. The asset-file tests read cooked files through
  `engine/tests/unit/assets/captured_files.hpp` (a test loader that copies each entry).
- **The GS memory model** (M4 A3.1, D-69): `cargo test -p ember-gs` (every page unit reached
  once, round trips, layouts, rectangles, CSM1, shared vectors) and the C++ `GsSwizzle.*` on both
  platforms (the same vectors' FNV-1a 32, so Rust and C++ agree). The judge is the GS:
  `GsSwizzle.MatchesTheGs` (PS2 only) uploads linear PSMT8, PSMT4, PSMCT16 and PSMCT32 images
  through `Device::upload_image`, reads the blocks back with `Device::read_vram` as PSMCT32 rows of
  a 64-wide buffer (pixels, not blocks: encoded back as PSMCT32 at block 0 they are the raw blocks)
  and compares them with the model, including a base three blocks off a page (a seeded PSMT8 table
  defect failed it in the three PSMT8 cases). PCSX2 emulates GS memory; a console is still the judge.
- **Displacement** (R6, D-66, D-71): `cargo test -p ember-tex` adds `ember-tex displacement`'s unit
  tests (borders 0 at every level, a ramp's gradient, the relief of a ripple the points miss), an
  `.edis` round trip and the golden `fixture.edis` of a 32x32 bricks fixture baked at 128;
  `SurfaceFiles.*` reads displace-cube's bricks cooked at 128. `Displacement.*` tests the reference
  (`renderer/displacement.hpp`: the shape, a ramp's tilt on two faces, the patch lookup, the white
  vertex in the material scale), `DisplaceHead.*` the EE's patch qwords and judgement and the PRIMs,
  `Scene.Displaced*` the refusals and a surface lit and moved out on both platforms; the fixture
  is `engine/tests/unit/renderer/displacement_fixture.hpp`. In PCSX2, `VuDisplace.*` runs the
  program: strips with ADC, triangles on the strip's diagonal, a level-8 patch over four windows, a
  patch across the near plane against the clipper's reference fans (a seeded ADC defect failed the
  two strip tests). `samples/displace-cube --smoketest` compares frames 60 (Both, level 8), 120
  (Displaced, 4), 180 (Bump), 240 (Wire, 2) and 300 (Both, 8, close: the near plane cuts patches)
  with `samples/displace-cube/references/{pc,ps2}/`; reruns match exactly on both platforms.
- **HD** (D-72): `DisplayMode.Hd*` (layouts, refusals, DISPLAY/SMODE2/CRT values worked out by
  hand), `VuFrameConstants.HdScreensFitTheWindow`, `Scene.DepthlessDrawsPaintInOrder` on both
  platforms (a later far quad covers a nearer one; a second pass lands on its first; a seeded
  "None keeps D16" on PC failed it). `samples/hires-cube --smoketest` captures 480i at frame 60,
  720p at 120 and 1080i at 180 (switched live) against `references/{pc,ps2}/`; reruns match
  exactly on both. Its countdown back to 480i and its input need eyes; the HD picture on a TV
  (component or HDMI), its setup and the GS's cost of it need a console.
- **VU1 programs** (D-59): `VuPrograms.*` and `VuFrameConstants.*` test the program manager and
  the frame constants on both platforms with fake programs (the REF + MPG uploads a bind writes,
  evictions, init's fit checks). In PCSX2, `VuStaticLit.*`, `VuDisplace.*`, `VuCanvasTriangles.*` and
  `VuPassthrough.*` run the real programs and read VU1 data memory (`0x1100C000`) or VRAM back:
  StaticLit's clipped fans against an EE copy of the clipper's algorithm, its lit colours against
  `renderer/lighting.hpp`, each window kicked once a pass (VRAM), canvas batches in both
  double-buffer halves with no FLUSH. VU1's integer stores write 16 bits zero-extended into the
  lane: read an `int16` lane as `s16`. **Check the build's exit status before a run**: a VUSL
  change that no longer fits micro memory fails only the VU step, and the previous ELF still runs
  (a seeded defect "passed" that way). PCSX2 runs a program to its end at MSCAL, so a missing
  null-tag kick or a double-buffer overrun shows only on a console.
- **Pipelined vs serial frames** (D-58): PS2 frames are pipelined by default; `--serial-frames`
  waits for each chain before the next is built. Pair a pipelined frame log with a serial one of
  the same build (performance.md). The display list's unit tests (`DisplayList.*`) run on both
  platforms with a memcpy drain, and in PCSX2 also through the real scratchpad.
- **PC GPU unit tests** (`VkDevice.*`, `PcBackend.*`) run a headless Vulkan device: uploads read
  back, frames captured, the splash compared whole with its data. Without a device (CI with no GPU)
  each logs `skip: no Vulkan device` and passes, so a skip is not a pass of the GPU path: check the
  log says otherwise. They turn validation on and fail if it reports anything; on macOS run them
  with `DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib`, or the layer does not load and the check
  proves nothing. `--gpu-validation on|off` switches validation in any PC run (default on in
  Debug builds, off in Profile and Release).

## Crash triage

- Resolve addresses against the **same build's unstripped ELF**. `ember-run` does it for every
  crash report it sees (the `#N 0x...` lines) and writes `crash.txt` in the run's folder; by hand,
  `mips64r5900el-ps2-elf-addr2line -f -C -i -e <elf> <address>...`. Debug and Profile log the
  registers and the call stack after every fatal error and CPU exception and halt on the red debug
  screen (D-51, core.md §2); the runner reads the log up to `crash report end` and then stops the
  emulator. On a console the log file is the only report: fatal reports reach every sink whatever
  the filters say.
- **Testing the reports:** `samples/crash-test` (`ember-run run build/ps2-debug/bin/crash-test.elf
  -- --crash trap|smashed|thread|fatal|verify|assert|screen`) crashes on frame 30, while the renderer
  has work queued. The agent checks the log and the symbolized frames (`crash_test_level_3`, `_2`,
  `_1`, then `game::run`; a tail call can leave a function out, as GCC does with
  `CrashTest::update`); the red screen and `screen`'s test page need the user's eyes. `screen`
  waits forever, so run it with `--timeout`.
- **Graphics path stalls:** `--crash gif-stall` (a DIRECT whose GIF tag wants more data: `GIF_STAT
  OPH=1 APATH=PATH2`, `VIF1_STAT VGW=1` at a FLUSH) and `--crash vu-stall` (an endless microprogram:
  `VIF1_STAT VEW=1`, `VPU_STAT VBS1=1`, "last MSCAL was 1024"). Each dumps within about a second and
  names `report_stall` <- `gfx::dma::wait` <- `dma::Frames::wait_idle` <- `Frames::kick` <-
  `Backend::submit` <- `Renderer::end_frame` (with pipelined frames, the next frame's kick meets
  the stall; GCC may inline `Frames::kick` into `submit`, which then calls `wait_idle` itself). The
  VU1 part names the program at the last MSCAL and describes both double-buffer halves. **`vu-stall` needs PCSX2's
  MTVU off** (`[EmuCore/Speedhacks] vuThread = false`, under the ini backup rule): with the VU thread
  on, PCSX2 blocks the EE behind a VU1 that never ends, so no EE code runs and the watchdog never
  fires. A console's EE keeps running.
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
