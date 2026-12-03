---
paths:
  - "engine/mem/**"
  - "engine/assets/**"
  - "engine/ps2/boot.cpp"
  - "engine/ps2/gfx/vram/**"
  - "engine/ps2/gfx/dma/**"
  - "engine/containers/**"
  - "docs/architecture/budgets.md"
---

# Memory: allocators, ledgers and budgets

Allocator API and layout are in docs/architecture/core.md section 3; numeric budgets (EE RAM, VRAM,
VU1, IOP, SPU2, frame time) are in docs/architecture/budgets.md and are re-measured at every
milestone gate. Do not copy budget numbers into code comments or other rules.

## Allocator rules

- All engine allocation goes through `mem::alloc/create/make_unique` with an explicit `mem::Tag`;
  `ember-lint` rejects raw `new`/`delete`/`malloc`/`free` in `engine/` and `samples/` outside
  `engine/mem/` and the platform heaps (D-34). PS2 routes libc and global `new` into the heap
  (C library ledger, `Tag::Untagged`); PC leaves the process allocator to third-party code.
  Default alignment is 8; over-alignment is requested with `mem::Alignment` (decision D-14):
  `Vec4`/`Mat4` owners `Align16`; DMA, SIF and IPU buffers `Align64` in whole 64-byte units.
- The heap takes the whole `sbrk` range in crt0's weak `_ps2sdk_memory_init()` hook, before libcglue
  and any constructor; nothing else may call `sbrk`. Never vendor an allocator that sizes itself
  from `sysconf` (it returns -1: a vendored dlmalloc black-screened until its page size was pinned
  to 4096). (quake2-ps2 ps2-platform)
- **Nothing allocates before `main`** (`mem::enter_main()`; a tagged allocation before it is fatal).
  A global whose constructor allocates uses `DeferredObject<T>` storage that its owner constructs
  and destroys. Every image starts at ledger 0/0/0, and full shutdown returns to it exactly.
  (doom3-bfg-ps2 memory-budget)
- The general heap's owner thread is the main thread (`sys::current_thread_id()` recorded by
  `enter_main()`): **tracking builds fail** if another thread allocates or frees. The loader
  thread never allocates; a request's destination is a main-thread allocation the request owns
  until it lands or is cancelled.
- Small tier (<= 256 B) has no per-allocation header: 94% of allocations are tiny, and per-allocation
  overhead under dlmalloc was 25% of backing (3.3 MB) at one port's boot. Count allocations, not only
  bytes, when judging memory work. Large allocations are 16-byte granule TLSF with an 8-byte header.
- Tracking builds (`EMBER_ENABLE_MEM_TRACKING`): freed memory is poisoned `0xDEADBEEF`, fresh memory
  `0xCDCDCDCD`, poison is checked on reuse; double free, foreign free and wrong-thread use are fatal.
  Keep tracking out of Profile/Release; they keep no per-tag ledgers.
- Allocation failure of required memory is `fatal_error` naming the tag and size (listing every live
  tag first in tracking builds). Callers that can recover use `try_alloc` or the streaming heap's
  invalid handle.
- Loaders must check every allocation: an image decoder that walks past an allocation failure
  faults. Cook console-scale art (an HD PNG decodes to many MB in EE RAM). (LESSONS_LEARNED ch. 10)
- Size scratch from the actual need, never from a worst-case macro: one routine reserved
  multi-megabyte scratch for tiny models because a constant was reused as granularity.
- Initialize allocated structs completely (zero before field-by-field init): an uninitialized padding
  bitfield became a heap-layout lottery crash that hid for years. (LESSONS_LEARNED ch. 20)

## Streaming heap and DMA fences

- It is a fixed region carved at boot (not part of the general arena); blocks are addressed by
  `StreamHandle { index, generation }`. Owners resolve a handle when they use it or pin it.
- `compact()` runs at the frame fence within a byte budget. A block moves only if it is unpinned and
  `last_used_frame < completed_frame` (no chain still in flight REFs it). Call `mark_used(handle,
  frame)` for everything a display-list chain REFs.
- After a move: `SyncDCache` on the destination (DMA reads physical memory), then the owner's relocate
  callback patches cached absolute addresses (REF tags in cooked batches, texture image pointers).
- **Pin** for asynchronous readers: SIF DMA from the loader, IPU input/output, IOP bank transfers.
  Copies leave only once `chain_done` says no chain still uploads from them.
- Streaming-heap OOM is never fatal: `alloc` returns an invalid handle and the asset manager evicts
  by priority. Missing models draw nothing; textures keep a resident low-mip fallback (D-15).
- Fixed segregated heaps for textures vs models were rejected in quake2-ps2: a partition must cover
  max(textures+models) + max(everything else), which peak at different moments, costing ~1.2 MB more
  than fragmentation did (0.67-1.55 MB). A compacting region sharing the gap is the follow-up; that
  is what the streaming heap is.
- Textures are double-resident by design: pixels in EE RAM as DMA sources and in VRAM after upload.
  Evicting the EE copy means a texture must be rebuildable from its package.

## Stack

- Main stack size is `EMBER_MAIN_STACK_SIZE` (default 256 KiB, set via `-Wl,--defsym=_stack_size`);
  the SDK default of 128 KiB was overrun by a 154 KB menu session whose overflow landed in the old
  heap's untouched top and went unnoticed until vtables were corrupted.
- Tracking builds paint the stack and check the high-water mark every frame (fail once the bottom
  1 KiB is touched). Thread stacks are static arrays or `Tag::Core` `Align16` allocations.

## Measuring and ledgers

- Keep **three numbers apart**: tagged ledgers (requested / backing / allocations), arena commitment
  (arena less the gap between tiers), and fixed `PT_LOAD` (ELF code, data, BSS). Tagged backing
  lives inside the arena: never add it on top. Kernel (first MiB), stacks, VRAM and GS buffers are
  separate again.
- Across toolchains or small changes compare **tagged ledgers**, not the arena: arena commitment moves
  with allocation order alone (a dialog's rose 160 KB while peaks stayed within 15 KB), and untagged
  commitment depends on libc buffering. The `.bootdata` IRX blob counts in `PT_LOAD` but returns to
  the heap after boot; compare segments, or subtract it.
- Debug `PT_LOAD` depends on the SDK install path (ps2sdk's inline asserts embed `__FILE__`);
  compare debug sizes within one install. Release builds match across installs. Every ELF embeds its
  build time: compare sizes and reports, not bytes.
- Release builds keep no requested sizes or per-tag ledgers (requested equals backing): compare
  requested bytes and tags in tracking builds, backing and counts in either.
- **After unloading a level every `mem::Tag` ledger returns to its baseline** (gate rule; smoketests
  assert `ledgers_at_baseline()`). Warm caches that stay resident by design (string pools, fonts,
  console history, ImGui) once before comparing repeated-reload ledgers, then require exact
  stability. Compare reset-cycle memory at equivalent drained boundaries and state which pools were
  measured.
- **The worst moment is a level transition**, not any level: the outgoing data can overlap the
  incoming. Every out-of-memory failure in quake2-ps2 happened there. Free-before-load (a touch-only
  pass, free what is not re-registered, then the real load) cut one port's worst moment by 1.4 MB.
  Watch peak and per-transition load-peak lines; do not compare summaries from before that
  instrumentation changed.
- Things held across a load in hi-res mode (extra chain copies, fixup lists) make it the tightest
  mode: anything new held across a load needs a full cycle test there.
- Scale tests: a map that does not fit yet can be measured with a larger arena (PCSX2 `ExtraMemory`)
  for one run; that edits an emulator setting, so see testing.md for the rule.
- Streams/buffers tied to playback (music, movie rings) are allocated when a stream opens and freed
  when it closes; loading screens stop them, so they are never held across a level load.

## Corruption forensics

- An allocator exception can expose earlier corruption: resolve `EPC` and `ra` against the matching
  ELF, then distinguish the failing reader from the writer. Padding that "fixes" it only localizes
  layout sensitivity. Walk the heap with the validator (tracking builds), label the allocation
  before, and remember a member-array overrun in a heap object is heap corruption. A staging array
  sized from a comment, not the code, was one such writer. Remove per-frame scaffolding once the
  fault is fixed. (LESSONS_LEARNED ch. 24)
- ASan on host only sees overruns that leave an object; heap-allocate the object under test and poison
  what must not be read (testing.md).

## Where budgets live

- EE RAM split, VRAM profiles, VU1/IOP/SPU2 sizes and frame-time stages:
  docs/architecture/budgets.md. VRAM profile table: docs/architecture/rendering.md section 1.6.
- Cooker budget warnings (batches, vertices, textures per section) and the PAL default profile are
  decided at milestone gates; record changes in docs/decisions.md.
