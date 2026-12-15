---
paths:
  - "engine/ps2/**"
  - "engine/sys/**"
  - "engine/pc/sys/**"
  - "cmake/toolchains/**"
---

# PS2 platform and ps2sdk facts

Machine model: the EE (R5900 + VU0/VU1, GIF, VIF, DMAC, IPU), the IOP (own CPU, 2 MiB, runs the
IRX modules, owns pad/memory card/USB/HDD/CD/SPU2) and the GS are separate machines joined by DMA
and SIF RPC. EE, IOP, VU and GS addresses, caches and completion events are separate contracts: for
any API that takes a pointer, ask whose address space it lives in. (LESSONS_LEARNED ch. 1)
Four witnesses differ: PC, PCSX2, ps2link and real hardware. Hardware is the judge; see testing.md.

## EE FPU

- **No IEEE Inf/NaN on COP1.** Exponent 255 holds ordinary numbers, so the EE's largest float is
  `0x7FFFFFFF` (about 6.8e38; the EE compiler's `__FLT_MAX__` is that, a NaN on a PC). Divide by
  zero saturates to it, denormals flush to zero, rounding is toward zero. Saturated values are
  not IEEE-representable: compare with `>= math::kFloatMax` (the IEEE maximum), not `==`.
  `normalize(zero)` gives `(0,0,0)` on target and NaN on a host; this once vetoed valid ears in a
  triangulator (714 faces with holes on target vs 4 on host). Guard degenerate vectors
  explicitly; never rely on NaN propagation. Host debug builds assert finiteness at API
  boundaries.
- Host test harnesses must emulate the EE FPU (`1/sqrt(0)` gives FLT_MAX), or target-only bugs do
  not reproduce.
- **The EE compiler rounds decimal float literals and constant folds toward zero**: `0.1f` is
  `0x3DCCCCCC` on target (`0x3DCCCCCD` on a PC), pi is `0x40490FDA` (not `...DB`), and
  `1.17549435e-38f` becomes a denormal (zero at run time). A constant that must be exact on both
  platforms is a bit pattern (`math::float_from_bits`, `kPi`), and golden test values are stored as
  bits. A host harness will not reproduce shipped constant bytes; read the ELF's `.rodata`.
  (quake2-ps2 ps2-platform; measured with GCC 15 for the math module)
- `double` is libgcc soft-float (banned in engine code, see cpp-style.md). Results are not
  bit-identical between PC and PS2 even with the same polynomials; tests compare with tolerances.

## Threads, priorities, interrupts

- **No time slicing on the EE or the IOP.** A thread runs until it blocks or a higher-priority
  thread (lower number on the IOP) becomes ready. The priority table in system.md is the
  contract: a lower-priority thread (loader, network) runs only while main sleeps, so the vsync
  wait must sleep on a semaphore and never spin.
- A background loader thread never allocates, logs, opens or closes files, or touches the engine;
  it reads into memory it was given. The main thread opens/closes descriptors and forgets them
  in the loader before `close`. Both threads may make file RPCs (fio and fileXio clients lock
  their buffers with a semaphore) but one waits behind the other's chunk in flight.
  (doom3-bfg-ps2 ps2-platform)
- Thread stacks: static arrays or `mem::alloc(Tag::Core, Align16)`. A spinning wait at the highest
  priority freezes everything below it; waits on GS completion must sleep on a semaphore signalled
  from the interrupt, with a watchdog in assert builds. A late hi-res pass froze the EE for this
  reason. (quake2-ps2 gs-renderer)
- **INTC is edge-triggered and the GS holds its interrupt line while any unmasked CSR event is
  pending.** A handler that services one event per interrupt (`if SIGNAL ... else if VSYNC`) can
  leave the line high with no new edge ever latching: GS interrupts stop and the next semaphore
  wait sleeps forever (IOP stays alive, so the machine looks half-dead). The handler must loop,
  servicing and clearing every set CSR bit (always clear FINISH) until none is pending, and toggle
  the IMR on the way out (`iGsPutIMR`) to force a fresh edge. (LESSONS_LEARNED ch. 20, quake2-ps2
  gs-renderer)
- **`GsPutIMR` returns the mask it just set, not the old one.** Read the old mask with `GsGetIMR`
  first and restore that; restoring `GsPutIMR`'s return leaves FINISH masked forever.
- Use semaphore signalling from handlers (`Semaphore::signal_from_interrupt`, iSignalSema);
  `Intc::VblankStart` (`INTC_VBLANK_S`) is the vsync source. A queued vblank proves an edge
  occurred, not that blanking is active when it is handled.
- **Kernel threads go through `ember::sys`** (system.md §1, D-44; ember-lint `thread-api` bans the
  kernel calls elsewhere). What the wrappers handle, for anyone touching them:
  - ps2sdk's `InitThread` puts `main()` at priority 1 and runs its own helper thread at 0; lower
    numbers run first.
  - Threads get `gp_reg = &_gp` (`-G0` engine code does not use `$gp`, SDK code may).
  - `DeleteThread` refuses a thread that is not dormant: a joiner that outranks the thread finds
    it READY after its done signal, so join terminates before deleting. A thread left undeleted on
    a stack the next thread reuses resumes on top of it (a seeded defect hung PCSX2 this way).
  - Every INTC handler ends with `ExitHandler()` (`sync; ei`). ps2sdk's TIM2 handler already does
    for timer-alarm callbacks, which must not.
  - **An enabled INTC line with no handler freezes the program**: the kernel re-enters for it
    forever. Disable the line with its last handler (`InterruptHandler` counts them).
  - `DelayThread` creates and deletes a semaphore per call and fails with interrupts disabled;
    `TimerUSec2BusClock` inside it overflows from 30 s, so `sleep_us` sleeps in 1 s steps.
  - A timer-alarm callback returning 0 lets ps2sdk free the alarm, and the id can come back for
    another one: never release a one-shot alarm that fired.
  - The toolchain links pthreads (`-lpthread -lpthreadglue` in the specs), and `<thread>` compiles,
    but their stacks come from `malloc` and their priorities are not the contract's: banned.
  - `kernel_util.h` (`WaitSemaEx`) has no `extern "C"` guard; wrap the include.
- ps2sdk uses timers T2 and T3. T0 and T1 are free; T1 clocked by H-blank counts hi-res lines far
  cheaper than an HSINT per line (which cost a quarter of the EE).
- **Clocks** (`ember::time`, core.md §7, D-42):
  - COP0 Count (`mfc0 $9`, `time::cycles()`) counts EE cycles at 294.912 MHz. It is one
    instruction, safe in interrupt handlers, and wraps every 14.6 s, so subtract readings as u32.
  - ps2sdk's T2 system time (`GetTimerSystemTime`, `time::now()`) is 64-bit bus-clock ticks
    (147.456 MHz) that never wrap. ps2sdk runs T2 at BUSCLK/256, so it moves in 1.74 µs steps. It
    disables and re-enables interrupts, so handlers use `iGetTimerSystemTime`. Linking it links
    the startup hook that runs `InitTimer(2)`.
  - Engine code reads time only through `ember::time` (ember-lint `time-api`).
- A watchdog that names a wedge: latch a checkpoint colour, and let a vblank handler (it still
  fires while main is parked) stamp it into BGCOLOR after the frame counter stalls, blinking
  against a colour read from DMA/VIF/GS status. Never paint BGCOLOR per checkpoint on a shipping
  frame. (LESSONS_LEARNED ch. 20)
- `nopdelay()` is about one million nops (~17 ms). A `100000 * nopdelay()` failure path is a hang;
  use small bounded waits.

## Cache and DMA coherency

- The EE D-cache has 64-byte lines. **Any EE buffer that is a SIF DMA target** (`SifRpcGetOtherData`,
  `SifSetDma`, memory card bounce buffers, `iox_dirent_t`, libmc/libcdvd results) must be
  `alignas(64)` and sized in whole 64-byte units. The DMAC ignores low address bits, and a
  neighbour's dirty line can be written back over the DMA'd bytes. A plain `static char[128]` is
  only 8-aligned. Check with `nm`. Static storage also satisfies the "alive until RPC completes"
  rule; stack buffers corrupt return addresses.
- `SyncDCache(begin, end)` before any DMA that reads CPU-written memory, and `SyncDCache`/invalidate
  after any DMA that writes memory the CPU will read. **`dma_channel_send_chain` writes back only
  the tag buffer**, never the data its REF tags point at: anything the CPU wrote and a chain REFs
  needs its own `SyncDCache`. PCSX2 has no data cache, so only a console shows it (CLUT uploads
  drew nothing but untextured fills). (quake2-ps2 ps2-platform)
- Ember code calls `sys::write_back(span)` and `sys::invalidate_dcache(span)`
  (`engine/ps2/sys/sync.hpp`), not `SyncDCache`/`InvalidDCache` directly: any span, any element
  type, and `<kernel.h>` stays out of the callers.
- Data the IOP DMA'd into EE RAM is read through the uncached mirror (`addr | 0x20000000`) or after
  an invalidate; the cache may hold old lines. (LESSONS_LEARNED ch. 16)
- Streaming-heap moves call `SyncDCache` on the destination; see memory.md.
- Retain asynchronous RPC client storage until the transaction completes; a timeout does not
  release it. Distinguish queue admission (reply acknowledges the command copy) from execution.
  (LESSONS_LEARNED ch. 3, ch. 30)
- `sceSifBindRpc` blocks until the server replies, and an unregistered server never replies. For
  probes use `SIF_RPC_M_NOWAIT` with persistent client storage and prove the previous bind idle
  with `sceSifCheckStatRpc` before retrying. `padInit` and `sceCdInit` also bind in endless loops;
  start their modules first and bound the wait yourself.
- Alignment is part of the asset format: `(container + payload_offset + element_offset) % A == 0`
  for the operation's real requirement (qword DMA vs int16 loads differ). Pad in the producer,
  record padded offsets, validate absolute addresses when a loader accepts caller buffers.
  (LESSONS_LEARNED ch. 34)

## ps2sdk traps: do not trust it on sight

- **`sysconf()` returns -1/`EINVAL` for every name**, `_SC_PAGE_SIZE` included; `tcgetattr` etc.
  return -1/`ENOSYS`. A page size taken from `sysconf` black-screened an ELF. Pin constants
  (4096) in third-party code; read the SDK source (libcglue `glue.c`) before relying on a libc
  call.
- **Register-packing macros are unsafe.** `VU_GS_PRIM`/`VU_GS_GIFTAG` (packet2_utils.h) do not
  parenthesize parameters, so `blended ? 1 : 0` as ABE parsed as `blended ? 1 : (0 << 6)` and
  blending silently never happened. `GS_SET_DIMX` masks the signed 3-bit dither entries with `0x3`
  (a brightening bias; libdraw's `draw_dither_matrix` inherits it; `GS_SET_FMSK16` writes G where
  B goes). Ember links none of libgraph, libdraw, packet2 or libdma and includes none of their
  headers (D-55, ember-lint `gfx-sdk`): its own constexpr encoders (`engine/ps2/gfx/`: GS registers,
  GIF tags, VIFcodes, DMA tags) mask every field, assert in Debug when a value does not fit, and
  are checked against hand-assembled values on both platforms. If a GS feature "isn't enabled",
  print the encoded value and compare it with the manual's bit table.
- `packet_init`/`packet2_create` each `calloc` a header and `memalign(64)` the buffer (one reason
  Ember writes chains into buffers it owns: `dma::DisplayList` for frames, `dma::ChainBuilder`
  for one-shots).
- **`TimerUSec2BusClock` overflows**: it returns `u64` but multiplies `seconds * kBUSCLK` in `u32`
  (147,456,000 bus ticks/s), so 30 s or more wraps (90 s became ~2.6 s). Use Ember's own
  conversion, or a wide multiply of the 1-second result.
- **`close()` on a fileXio path (`mass:`, `pfs:`) returns a positive number on success** (the
  descriptor's slot). Only `< 0` is failure; `host:` returns 0, so PCSX2 host runs hide the bug.
  `close(fd) == 0` checks switched logging off on every USB/HDD run. The same applies to
  `closedir` (returns 2 on bdmfs_fatfs). newlib's `fclose` is fine. bdmfs_fatfs `write` returns 0
  (not an error code) when FatFs fails.
- **libcglue rewrites every path `open()` gets**: a path without a device prefix takes the cwd and
  a `\` separator. Keep every path device-prefixed (`host:`, `massN:`, `pfs0:`, `cdrom0:`, `mc0:`);
  `mass:` is `mass0:`. Do not include `io_common.h` in C++ (its `#error` fires in the clangd view);
  define the few `FIO_O_*` constants needed. libcglue's `_libcglue_fdman_path_ops` is the hook
  every `open/stat/remove/mkdir` goes through; `fileXioInit` swaps it and callbacks return
  `-errno`. `st_blksize` comes from the device.
- newlib is built with `HAVE_BLKSIZE`: stdio sizes buffers from `st_blksize` (16 KB on `host:`, the
  fileXio buffer on `mass:`/`pfs:`). A seek outside the buffer reads the aligned block below the
  target (up to 64 KB extra). Prefer the engine's `ReadFile`/`AsyncReader` over stdio streams.
- ROM FILEIO (`host:`): `remove()` lacks a `break` and also runs `mkdir(path)`;
  `sbv_patch_fileio()` fixes it. fio has no `rename()` (`ENOSYS`); keep that failure rather than a
  non-atomic copy/delete. PCSX2 reports `-5` (EIO, not ENOENT) for a missing `host:` file and
  `ENODEV` for a successful remove; do not generalize those to other devices. Through fileXio
  the remove reports -19 whether or not a file was removed (fs checks the file before and after),
  and `fileXioLseek64` fails on `host:` (-9: iomanX gives no 64-bit seek to an old-ioman device),
  so `host:` seeks with the 32-bit `fileXioLseek`. SDK
  `io_to_posix_time` expects a two-byte year; do not trust timestamps from `host:`.
- `sbv_patch_enable_lmb()` returns 1 without patching for an already-patched or unrecognised ROM
  LOADFILE; verify the next buffer-loaded module appears in the module list.
- `fileXioSetRWBufferSize` frees the old buffer before allocating; on failure the buffer is null
  and every later read DMAs from IOP address 0. On a nonzero result set the stock 16 KB again.
- `sceCdSync(0)` spins (starving every lower-priority thread with no time slicing): poll
  `sceCdSync(1)` with `DelayThread`. `sceCdRead` returns 0 when the N-command semaphore is busy or
  the drive is not ready: hold your own semaphore across a read and retry on 0. libcdvd writes back
  and invalidates the destination itself, but only 64-byte-aligned memory may be DMA'd.
- `GS_MODE_DTV_480P` is `0x50`, not `0x32`. On Windows hosts a native EE assembler needs Win32
  paths in `.incbin` (`cygpath -m`).
- Fork canary: when linking forked or local libraries, link by explicit path and include their
  headers before the toolchain's; print a one-line banner at startup to prove linkage.
  (LESSONS_LEARNED ch. 4)

## Boot, stack and heap hooks

- The heap takes all of `sbrk`'s range in crt0's weak `_ps2sdk_memory_init()` hook, which runs
  after `SetupHeap` and before libcglue startup and every constructor. Nothing else may call
  `sbrk`. The kernel puts the main stack at the top of RAM and `EndOfHeap()` is its bottom.
- The SDK linkfile only `PROVIDE`s `_stack_size` (128 KiB). Ember sets it with
  `-Wl,--defsym=_stack_size=...` from `EMBER_MAIN_STACK_SIZE` (default 256 KiB). A menu session in
  doom3-bfg-ps2 peaked at 154 KB, past 128 KiB. Tracking builds paint the stack and check the high
  water mark every frame (memory.md).
- With `EMBER_ENABLE_EXCEPTION_HANDLER` (D-51; on except in Release), `debug::install_crash_handlers()`
  installs libeedebug's level 1 exception handlers first in every EE `main` (`game::run`, the test
  runner).

## Fatal paths and crash reports

- **The exception handler cannot print where it runs.** libeedebug calls it at exception level on
  its own stack: no SIF RPC can complete and newlib's `printf` faults (state pointer null). The
  handler only copies the frame's registers, then points the frame's EPC and `$sp` at a report
  function with its own stack (~16 KB) and returns; `eret` resumes the faulting thread there as
  ordinary thread code. Keep anything needing the IOP out of the handler itself.
- A fatal-error screen must reset the GS data paths first, in libgs `GsResetPath` order: stop DMA
  channels 1 and 2 under a DMAC suspend, then reset VIF1, VU1 (if the thread has COP2) and the
  GIF. Otherwise a wedged pipeline leaves the GIF held and the screen spins on a green display.
  Only a console shows the difference. Any new fatal-path screen goes through this reset.
- Anything printed on a fatal path goes through `log::write_always`, which reaches every enabled
  sink whatever the filters say and then calls each sink's `flush`: the log file drains its
  appender (and the frame log's) synchronously, within 2 s, so a console crash leaves a report in
  the file. stdout is off on a standalone console (nothing reads it); the debug screen shows the
  report there.
- Resolve crash addresses against the **same build's unstripped ELF**
  (`mips64r5900el-ps2-elf-addr2line -f -C -e <elf> <addr>`, or `ember-run`'s symbolizer). Allocator
  faults expose earlier corruption: distinguish the failing reader from the writer; padding that
  hides the fault only localizes layout sensitivity.
- To test the handler use an unconditional trap (`teq $zero, $zero`); `move $sp, $zero` first
  gives a smashed stack. A null load/store is useless in PCSX2: it logs `TLB Miss` and skips the
  access without raising an exception. `samples/crash-test` does all of these (testing.md).
- **Unwinding traps.** A call that ends a `noreturn` function returns to the first instruction of
  the next function: decode the caller's frame from the call (`return address - 8`), never from
  the return address (mips_unwind.cpp). A capture must not end in a tail call to the walker: `return
  walk(...)` compiled to `j walk` from a function that never spilled `$ra`, and the walk decoded
  nothing (`capture_callstack` uses the result after the call). An exception can strike where the
  function has no frame (a leaf, or a path GCC shrink-wrapped before the frame opens): the backward
  scan then reads the previous function's prologue. `walk_fault` checks the live `$ra`: when its
  call is a `jal` to the faulting function, that call is the first frame (mips_unwind.hpp).
- A VU1 data-memory dump that repeats one output shape throughout means a microprogram looped on a
  corrupt count (see vu-microprograms.md).

## PCSX2 versus hardware (what lies)

- PCSX2 has no EE data cache by default, no GS-internal cost, no VU1 timing, tolerant GS register
  validation (TEST.ZTE 0), no CRT/DISPLAY register fidelity (magnification, DX/DY unless
  `pcrtc_offsets`), no large-ST precision loss, smooth trilinear where hardware bands, and no
  VU double-buffer overruns. It also loads a ROM image with its own IOP and `host:` faked via HLE.
- A real console is needed for: DMA coherency (SyncDCache), VU memory overruns, display modes,
  ST precision, IOP boot from USB/HDD/disc, timing and any "works through ps2link only" claim.
  Standalone IOP boot behaves differently from ps2link (ps2link leaves a friendlier IOP).
- Dev builds over ps2link must not `SifIopReset` (it kills the SMAP network the loader runs on);
  use the boot-profile switch in iop.md.
