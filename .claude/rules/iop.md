---
paths:
  - "engine/ps2/sys/iop/**"
  - "engine/ps2/sys/fs/**"
  - "engine/ps2/sys/save/**"
  - "engine/ps2/sys/input/**"
  - "engine/ps2/iop_modules/**"
  - "engine/ps2/audio/**"
  - "engine/ps2/video/**"
  - "cmake/EmberIrx.cmake"
  - "cmake/toolchains/ps2-iop.cmake"
---

# IOP, IRX modules, SPU2 and storage devices

The EE-side module manager is `ember::sys::iop` (`engine/ps2/sys/iop/`); IRX sources run on the IOP
(`engine/ps2/iop_modules/`). Boot flow and device table: docs/architecture/system.md sections 2-3.
EE-side DMA and cache rules are in ps2-platform.md.

## Boot and module loading

- **Always reset the IOP on console boots** (`SifIopReset("", 0)` + `SifIopSync`, then
  `SifInitRpc(0)` and the sbv patches `sbv_patch_enable_lmb` and `sbv_patch_disable_prefix_check`),
  before any buffer-loaded module. A launcher's leftover modules (usbhdfsd, its usbd) froze runs, and
  a module loaded with `SifExecModuleBuffer` can return a positive id yet never register its RPC
  server if the IOP is in the wrong inherited state (ps2link and PCSX2 hide this).
  Standalone boot is tested separately from ps2link. (quake2-ps2 ps2-platform, LESSONS_LEARNED ch. 3)
- **On `host:` (PCSX2 / ps2link) do not reset**: `sbv_patch_enable_lmb()` alone lets
  `SifExecModuleBuffer` load embedded IRX without disturbing open `host:` handles; also apply
  `sbv_patch_fileio()`. A reset kills ps2link's SMAP network and console (you must power-cycle).
  Use the `BootProfile` switch; keep `SifInitRpc(0)` and the patches on both paths.
- `sbv_patch_enable_lmb()` returns 1 without patching for an already-patched or unrecognised ROM
  LOADFILE; check the next buffer-loaded module actually shows up.
- **ROM SIO2MAN/PADMAN imply ROM MCMAN/MCSERV** (same 1.x family). ps2sdk's `mcman` needs ps2sdk's
  `sio2man`, so the families cannot be mixed. Load ROM modules once (SIO2MAN must not load twice).
  Use the plain modules, not the `X*` variants. The ROM's PADMAN and MCMAN link only against
  SIO2MAN 1.x.
- **Never LOADFILE an IRX straight off `mass:`** (`SifLoadStartModule` on a drive path): FatFs runs on
  LOADFILE's 2 KB thread stack via the ROM ioman hook into iomanX and overflows it (a console hung
  loading `ps2kbd`). The EE reads the file and calls `SifExecModuleBuffer`.
- After a reset no drive is readable until the storage drivers run, so the boot IRX set is embedded
  (`.bootdata`, `ember_embed_irx`) at the first page past `_end`; the heap holds it as its first block
  until `release_boot_data()`. Later drivers are loose files the EE reads and starts.
- All module loading and sbv patches live in the module manager (ember-lint `iop-api`). Subsystems
  ask for a driver (`require(ModuleId)`) and set up only their EE library; each driver comes up
  once. `SifExecModuleBuffer` returns a positive id even when the module's start returned
  NO_RESIDENT_END (1) and it was unloaded again: check the result too. In PCSX2 without DEV9,
  `ps2dev9` does exactly that. Track module loader readiness separately from device presence (HDD
  success has reset/patched the IOP without starting usbd).
- libpad's `padInit` binds PADMAN in an endless loop and `mcInit` spins forever if MCSERV is not
  running: start the modules, wait for the server yourself (3 s at most), then init.
  `mcInit` calls `SifInitRpc(0)` unconditionally; do it in the owned boot sequence, not late.
- A launcher can leave a pad port open that keeps DMAing into EE memory every poll (it landed in
  `.text` in PCSX2). Close both ports in pad init; what landed before cannot be undone.
- No RPC reports free IOP memory; halve your way with `SifAllocIopHeap` for a boot report. Sound, the
  ROM pad and card drivers and the keyboard took ~312 KB of the largest free block in one port.
- Debug breadcrumbs when IOP boot hangs without `printf`: GS colour breadcrumbs through the normal
  frame boundary; PCSX2's log distinguishes exceptions from spins.
- `.bootdata` size is in `PT_LOAD`; compare segments (memory.md).

## IOP thread priorities

- The IOP kernel has no time slicing: a thread runs until it blocks or a higher-priority one (lower
  number) becomes ready; an interrupt's `iSignalSema`/`iWakeupThread` switches at its exit.
- **fileXio's RPC thread is priority 40** and an HDD read keeps it running (dev9's `SpdDmaTransfer`
  spins on the DMA with interrupts on), so any other server at 40 waits for the whole read: ps2sdk's
  audsrv (RPC thread 40, play thread 39) made free-space calls wait 8-65 ms behind loader reads and
  was fixed by starting it with `thpri=39`. Check a module's `CreateThread` priority before routing
  per-frame RPCs through it; give `ember_audio`'s RPC thread a priority above fileXio's.
- The module's RPC handler never blocks on file reads or SPU DMA: copy the request, signal the stream
  thread, return after consuming the command.

## Storage devices

- Device list: Host (ROM FILEIO via PCSX2 HostFs or ps2link), Usb (`mass0-9:`), Hdd (`pfs0:`), Disc
  (own ISO9660), MemoryCard. Always device-prefixed paths. Every file call is `ember::sys::fs`'s
  (ember-lint `fs-api`), and it calls fileXio directly on every boot profile, HostFs included
  (system.md §3, D-47): no newlib or libcglue path rewriting, no mixed descriptors. Console boot finds the ELF's folder from
  `argv[0]`: loaders spell it differently (`mass:/dir/x.elf`, `mass:dir/x.elf`,
  `hdd0:__common:pfs:/...`) and the IOP reset renumbers USB drives. PCSX2 passes `host:` plus the
  ELF's absolute host path, except with `-gameargs`: argv[0] is then the first argument, so a
  path without a device prefix makes the boot open `host:` to decide (`sys::boot`, system.md
  §2.1). Keep the path-length caps in mind (device + folder + names).
- **USB (BDM stack):** `iomanX`, `fileXio`, then `bdm`, `bdmfs_fatfs`, `usbd`, `usbmass_bd`, in that
  order, as both earlier ports load it (not legacy `usbhdfsd`, whose `mass:` is a different
  interface; with BDM `mass:` is `mass0:`, and bdmfs_fatfs serves `massN:` with N < 10, one per
  FAT/exFAT partition in mount order, GPT EFI/MS-reserved skipped). Probe all ten units and retry
  within a bounded deadline: a failed open at startup can mean mounting is not finished. If the EE reads through iomanX add `fileXio.irx` and `fileXioInit()`; do not mix
  fileXio and newlib descriptors.
- **Only `close()` puts a file on a FAT drive**: FatFs keeps the last partial sector in its own buffer
  and updates the directory size on `f_sync`/`f_close`; bdmfs_fatfs `sync` returns EIO and `fsync()`
  is ENOSYS. A file open across power-off can come back empty. Hence every flush of an Appender's
  `FileTarget` (the log file, the frame log) opens, appends and closes, on the BackgroundWriter's
  thread (system.md §1.2). Done per line on main it cost ~23 ms a line on a console; batched
  there, main pays a copy, and a flush waits for an idle loader. Check close/sync results and
  disable logging on failure.
- A USB read ends at a cluster boundary (FatFs `f_read`) and usbmass_bd caps a SCSI command at 128
  sectors (64 KB); a stick with 8 KB clusters yields 8 KB commands. Format sticks with 32 KB
  clusters when measuring. BDM caches reads under 8 sectors.
- fileXio serves a read in pieces of its IOP buffer (stock 16 KB; raise to 64 KB once the drive
  modules are loaded). PFS reads a whole run of contiguous zones up to the piece size, so the
  buffer sizes the ATA transfer. A call to the IOP's file server costs the drive's latency (33 ms for
  8 KB from USB, 12 ms from HDD in one measurement): gather neighbouring reads into 32 KiB chunks.
- **HDD:** modules in order `dev9`, `atad`, `ps2hdd`, `ps2fs`; use the standard `ps2hdd.irx` (the
  `-iomanx` variant is a virtual-disk build without DEV9/ATAD). Arguments are NUL-separated:
  ps2hdd `-o 4 -n 20` (the default single APA handle cannot enumerate while PFS is mounted), ps2fs
  `-m 1 -o 16 -n 40` (the default two open files is too few); cache buffers at least
  `2 * maxOpen + 8`. Missing hardware or failed HDD init must fall through to USB.
  Partitions: retain the launch partition before the reset, mount it read/write at `pfs0:`; others
  enumerate from `hdd0:`/`hdd1:` with `HDIOC_STATUS == 0`, `stat.mode == APA_TYPE_PFS`, no
  `APA_FLAG_SUB`; keep the winning mount and unmount misses first.
- **A PFS mount pays for the disk's layout twice** (APA chain walk, one seek per partition, then the
  free-zone bitmap): ~4 s for a large partition on a console with 90 partitions, and ps2hdd start is
  ~3.4 s waiting on the drive. The reset is cheap (175 ms); a small game partition early in the chain
  mounts faster.
- **PFS close does not persist metadata with mount flag 0**: only flag `0x02` (`PFS_MT_ROBUST`) flushes
  on close. `fileXioSync("pfs0:", 0)` flushes explicitly (blocking, returns negative SDK errors
  without setting errno). `WriteFile::flush` does this on PFS.
- fileXio buffer, ROM FILEIO quirks, `close()` return values: ps2-platform.md.
- **Disc:** own ISO9660 index plus `sceCdRead`, no `cdfs.irx` (4 open files, 16 KB reads, old ioman)
  and not the ROM's `cdrom0:` (upper-case names with `;1`; match case-insensitively with or without
  the version). Under PCSX2's image boot the ROM CDVDMAN/CDVDFSV load and `host:` points at the
  image's directory. CDVDFSV's IRX name is `cdvd_ee_driver` (checked resident before `sceCdInit`,
  which binds forever without it; measured in PCSX2 after a Disc boot's reset). A small image's
  index mounted in 51 ms. Burned CD/DVD-R is illegal media on a stock console (reads return zeros): use
  USB or HDD for development. Open PS2 Loader hooks `SifSetDma`: a game must reset the IOP once
  (any `SifIopReset` becomes OPL's reboot with its CDVDMAN/CDVDFSV); its game ID is the BOOT2 name,
  at most 11 characters; ROM PADMAN/MCMAN under OPL's freesio2 modes are untested.
- Keep any per-frame IOP file I/O off the main thread: the SDK file client and the IOP file server
  take one request at a time, so main waits behind a stream's read (a USB keyboard poll stalled a
  frame ~300 ms behind a loader read; it backs off while the loader is busy and polls at 4 Hz idle).

## Pad and memory card

- Open both ports (`padPortOpen`, 64-byte-aligned DMA area), run the libpad state machine per port
  (`padInfoMode`, `padSetMainMode(DUALSHOCK, LOCK)`, `padInfoAct`/`padSetActAlign`, `padRead`). The
  first controller that connects becomes active; re-detect on unplug.
- `padRead` returns 0 when padman reports a poll with no fresh data (length 0): do not drop analog for
  that frame. A worn DualShock 2 can rest >0.15 off centre: the dead zone is **0.25**.
- libmc: `mcInit(MC_TYPE_MC)` after the ROM modules; result and transfer buffers are 64-byte aligned
  static storage alive until RPC completion. `mcGetInfo`/`mcSync`: 0 and -1 can both be an OK card
  state (the first `mcGetInfo` after insertion returns -1), -2 is unformatted, below about -10 means
  no card. `mcOpen` takes IOP flags (`FIO_O_RDONLY` 1, `WRONLY` 2, create `0x200`), not newlib `O_*`;
  no `O_TRUNC` (delete then create); at most 3 open handles; no `mcRename` with the old MCSERV;
  `mcClose` commits through MCMAN's cache.
- libmc keeps one command in flight with no lock of its own, and a call made while one is pending
  returns that command's number (positive), not an error: hold one lock from the call to its
  result. `mcSync(0)` spins without yielding (it starves the loader): poll `mcSync(1)` (0 running,
  1 done, -1 nothing pending) with 1 ms sleeps and a deadline. `mcChdir` with a null "current
  directory" writes through the null pointer: use absolute paths. `mcGetInfo`'s outputs are
  written at completion, so they are static too.
- Measured in PCSX2 2.6 (ROM MCMAN/MCSERV, HostFs boot): MCSERV's IRX name is `mcserv`; SIO2MAN
  is not resident on a HostFs boot (started with MCMAN/MCSERV in 35 ms). No card answers -11. A
  blank card (all 0xFF, `scripts/make_memcard.py`) answers -2 on every probe; `mcFormat` takes
  0.9 s and the next probe answers 0 with 8000 KiB free. A formatted card already in the slot
  answers 0 on the first probe after `mcInit`, not -1. A folder holding one small file took 4 KiB
  (the folder 2, the file 1 plus its entry). A 20 KB save (header + deflate) took 0.5-0.8 s, a read
  0.12 s; card files persist across a SIGINT stop.
- PCSX2 holds a card busy for 300 vsyncs after its last write or erase (`MemcardBusy`) and asks
  before shutting down, warning of corruption. Runs that wrote a card wait it out before exiting
  (`fs::settle_memory_cards()`, in `game::run`).
- Pads (`sys::input::Pads`, measured in PCSX2 2.6, HostFs boot): `require(Padman)` started the ROM's
  SIO2MAN (3 ms) and PADMAN (12 ms); `padInit` then binds at once. Both ports reach ready as
  DualShocks with motors a few frames after open ("DS2 Config Finished … AL: On - AB: Locked - VS:
  Normal - VL: Normal" in the emulog). PADMAN 1.x cannot `padInit` again after `padEnd`: the
  driver stays bound for the run.
- The keyboard is `ModuleId::Ps2kbd` (embedded on request, `IRX_MODULES ps2kbd`; IRX name "PS2 USB
  keyboard driver"; needs usbd). On a HostFs boot usbd (26 KB) and ps2kbd (15 KB) started in 12 ms.
  libkbd opens `usbkbd:dev` through libcglue, which fileXio serves once fs has started it.
- A BIOS-browsable save needs a directory with `icon.sys` and an `.icn` model, or the browser says
  "Corrupted Data". The browser ignores the icon texture's alpha bit (transparent texels draw black).
  The `.icn` convention negates Y/Z and rotates about (0, 2.5, 0); verify in the real browser.
- Saves use A/B slots and CRCs so a failed write never loses the previous save; notify the player
  while the device is busy (`busy()`).

## SPU2 facts (for `ember_audio`)

- SPU2: 2 cores, 24 voices each, 2 MiB RAM, ADPCM only. It is a local-memory synth, not a stream
  player: music streams by refilling the ring half the voice just left.
- **Why a custom IRX**: audsrv owns core 1 and zeroes core 0's master volume and plays PCM (mixing
  and decoding stay on the EE); `ps2snd.irx` is buggy (re-reads the header as ADPCM, deletes its
  thread at EOF, no loop; `sndStreamOpen` deadlocked the IOP on `host:` and `mass:`).
  ps2sdk's audsrv ring loops its last ~106 ms through an underrun (its play thread advances the read
  cursor with nothing written): give `ember_audio` an explicit underrun policy (silence plus a counter)
  and hold behaviour around saves/loads. audsrv's IOP server has a single receive buffer, so two
  requests in flight can overwrite each other; do not design `ember_audio`'s RPC around concurrent
  clients without a protocol that retains storage per request.
- Libsd facts if used directly: `libsd.irx` alone is not the EE-facing server (that is `ps2snd`); load
  in that order. `sceSdVoiceTrans` takes an **IOP address** as source (EE pointers are meaningless);
  the SPU destination is the SPU byte address cast as a pointer value. Do not reuse one bounce buffer
  until the previous IOP-to-SPU DMA completed (it sounds like gritty radio noise); wait with
  `sceSdVoiceTransStatus`.
- At 48 kHz `PITCH = 0x1000` is unity; usable range `1..0x3FFF` (about -12 to +2 octaves); other
  encoding rates need a base pitch. For loops driven by game mix use instant attack and flat full
  sustain so `VOLL/VOLR` are the level.
- ADPCM block flags: loops set the first block `0x06` and the last `0x03`; one-shots set only the
  last block `0x01`. A good encoder picks best filter/shift per block, noise-shapes quantization
  error, keeps predictor history continuous and clamps input peaks.
- Voices: reserve by role (persistent loops, streams, recyclable one-shots) and identify playback by
  `(index, generation)`; validate generation and active state before every retained update/stop.
  Re-keying a playing voice steals it. Test stolen slots, overlapping instances and stale handles.
- VMIX and other core-wide registers are shared between SFX and music owners: OR in your bits and
  never clear the other side's; reserve voice masks up front.
- Stream ring: two voices (one per channel), two-half rings, file chunk-interleaved
  `[L chunk][R chunk]`, block flags make the ring self-loop, `NAX` says which half is being read,
  refill the half just left, rewind at EOF for loops. Poll `NAX` from the stream thread with a short
  `DelayThread`; an SPU IRQ handler must only signal the thread, never do file I/O. (The design lists
  IRQ refill; keep the handler to a semaphore signal.)
- **Ring geometry is a wire ABI.** Chunk size defines the encoded file stride, DMA read size, half-ring
  size, ring size, refill latency and legal addresses; encoder and IOP module derive one shared
  constant. A file encoded with another chunk size plays as if started twice (left gets the first
  passage, right the next: 0.597 s at 1024 blocks, 28 samples, 48 kHz). Deploy re-encoded data
  with the executable; check deployed bytes before debugging "sync" problems. Halving a chunk halves
  refill headroom: measure under the target storage latency and IOP load before shrinking rings.
- Streams keep ~2 s buffered on a shared drive (stereo 48 kHz ADPCM is ~55 KB/s). The status block is
  `SifSetDma`'d into a 64-byte-aligned EE buffer. The EE never waits on the IOP in `update()`: one
  `SIF_RPC_M_NOWAIT` call per frame and retain the client storage until the previous call finished.
- Keep rendering from waiting on music refill or diagnostics. Moving file I/O and SPU DMA to the IOP
  removed frame hitches and GS margin artifacts that EE-side streaming caused.
- Shared mix math (volumes, smoothing, ducking, pan) stays platform-neutral in `audio`; only the leaf
  "set this voice/stream" call differs per platform.

## Custom IRX build traps

- Build with the IOP toolchain and run `iopfixup`; provide your own `irx_imports.h` (avoid `*/` inside
  block comments there); import `memcpy`/`memset` from `sysclib` with `-nostdlib -fno-builtin`; read
  files on the IOP through `iomanX_*`, not the EE's `fileXio`.
