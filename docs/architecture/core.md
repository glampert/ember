# Core Library

The core library sits at the top level of `engine/` and is shared by every platform. It lives
in `namespace ember`, with a few sub-namespaces: `log`, `mem`, `math`, `json`, `time`, `profile`
and `test`. See [overview.md](overview.md) for the layering.

## 1. Types and attributes (`engine/types.hpp`)

```cpp
namespace ember {
// The fundamental types tamtypes.h uses, on every platform (not <cstdint>: on the EE,
// std::uint32_t is `unsigned long`, which doesn't convert to the SDK's u32*).
using u8 = unsigned char;   using u16 = unsigned short;  using u32 = unsigned int;  using u64 = unsigned long long;
using s8 = signed char;     using s16 = short;           using s32 = int;           using s64 = long long;
using f32 = float;          using usize = std::size_t;   using isize = std::ptrdiff_t;
#if EMBER_PLATFORM_PS2
using u128 = ::u128;                                // tamtypes.h: unsigned int __attribute__((mode(TI)))
#else
using u128 = unsigned __int128;
#endif
// qword_t's members and layout, but 16-byte aligned: qword_t itself is only 8-byte aligned on
// the EE ABI. to_sdk() converts at ps2sdk calls.
union alignas(16) Qword { u128 qw; u8 b[16]; u16 hw[8]; u32 sw[4]; u64 dw[2]; };
static_assert(sizeof(Qword) == 16 && alignof(Qword) == 16);
} // namespace ember

#define EMBER_FORCEINLINE inline __attribute__((always_inline))
#define EMBER_NOINLINE    __attribute__((noinline))
#define EMBER_COLD_FN     __attribute__((cold, noinline))      // + optimize("Os") on GCC
#define EMBER_PRINTF_FMT(fmt_index, first_arg) __attribute__((format(printf, fmt_index, first_arg)))
#define EMBER_RESTRICT    __restrict
```

`Qword` is the 128-bit DMA/VIF/GIF transfer unit. It mirrors ps2sdk's `qword_t` member for
member, and host tests use the same definition to build and decode packets. It is not an alias
of `qword_t` because, on the EE ABI, `qword_t` and `u128` are only 8-byte aligned; M0's build
caught this with a `static_assert`. `ember::u32` and `u64` are the SDK's own types, so printf
specifiers are the same on every platform: `%u` for 32 bits, `%llu` for 64 bits.

Code-generation rules from the earlier PS2 ports:
- **`double` is banned in engine code.** The EE does `double` in software, and in quake2-ps2 it
  caused most of the dropped frames. `-Wdouble-promotion` and `ember-lint` enforce the ban.
- GCC never emits `lq`/`sq` on its own. Use the `copy_qword`/`copy_qwords<N>`/`store_qword`
  helpers in `engine/qword.hpp` (ported from doom3-bfg-ps2's `qwords.h`; 16-byte memcpys on PC). Making `operator=` use `lq`/`sq` was measured at +56%
  instructions and rejected.
- `lq`/`sq` silently ignore the low 4 address bits, so a misaligned qword access corrupts data
  instead of faulting. `ld`/`sd` fault on addresses that are not 8-aligned.
- `__builtin_clz` and `__builtin_ctz` are libgcc calls on the EE. Use `count_leading_zeros()`,
  `count_trailing_zeros()` and `highest_bit_index()` from `engine/bits.hpp`, which compile to
  `plzcw` (`<bit>` on PC).
- Count memory operations, not instructions, when optimizing EE code.

Two small shared pieces for binary formats:
- **`make_4cc(a, b, c, d)`** (`engine/bits.hpp`) is a format's magic as the `u32` whose
  little-endian bytes are the four characters (`"EMBS"`, `"EINP"`).
- **`Platform`** (`engine/config.hpp`, `Ps2 = 1`, `Pc = 2`, `kPlatform`) is for files that record
  where they were made.

## 2. Assert, log and fatal error (`engine/assert.hpp`, `engine/log.hpp`)

```cpp
namespace ember::log {
enum class Level : u8 { Trace, Info, Warning, Error, Fatal };   // Fatal: fatal_error() only
enum class Channel : u8 { Core, Mem, Sys, Fs, Iop, Input, Gfx, Renderer, Assets, Audio, Video,
                          World, Physics, Net, Test, Game, Count };
void write(Level level, Channel channel, const char* fmt, ...) EMBER_PRINTF_FMT(3, 4);
void trace/info/warning/error(Channel channel, const char* fmt, ...) EMBER_PRINTF_FMT(2, 3);
// Always compiled in and unfiltered: fatal_error() and assertion failures.
void write_always(Level level, Channel channel, const char* fmt, ...) EMBER_PRINTF_FMT(3, 4);

// Runtime filters: minimum level (Trace in Debug, Info otherwise) and a per-channel switch.
void set_min_level(Level level);                 Level min_level();
void set_channel_enabled(Channel c, bool on);    bool channel_enabled(Channel c);
bool is_enabled(Level level, Channel channel);   // skip expensive argument preparation

// Extra destinations besides stdout; at most kMaxSinks, not owned. Lines are fully formatted
// ("[EMBER] <level> <channel>: <text>", at most kMaxLineLength - 1 chars), no newline.
class Sink { public: virtual ~Sink() = default; virtual void write(Level, Channel, const char* line) = 0; };
bool add_sink(Sink* sink);   void remove_sink(Sink* sink);
// !EMBER_ENABLE_LOG: write/trace/info/warning/error are empty inline functions and
// is_enabled() is false.
} // namespace ember::log

namespace ember {
[[noreturn]] EMBER_COLD_FN void fatal_error(const char* fmt, ...) EMBER_PRINTF_FMT(1, 2);   // all builds
}

#define EMBER_ASSERT(cond)          // Debug only; off in Profile and Release
#define EMBER_ASSERT_MSG(cond, ...)
#define EMBER_VERIFY(cond)          // every build; failure → fatal report and halt
#define EMBER_VERIFY_MSG(cond, ...)
```

Policy (carried over from doom3-bfg-ps2):
- Validate data at load and init time in **every** build, with `EMBER_VERIFY`.
- Per-frame checks are asserts only. Asserts are on in Debug and off in Profile and Release.
- Fatal paths are `EMBER_COLD_FN`; failure branches are `[[unlikely]]`.
- When logging is compiled out, log calls become empty inline functions. Their arguments must
  be free of side effects, which `ember-lint` checks.

Log sinks (`log::Sink`: `write` for every line; `flush`, which only `write_always` calls, so a
fatal report reaches each destination before the program halts; at most `kMaxSinks`, 6):
- **stdout** is a sink too, in the first slot from static initialisation. It reaches PCSX2's
  `emulog.txt`, a terminal, or the ps2client console, and flushes on warnings. On the PS2
  `sys::boot` asks `host:` whether it answers, before any IOP reset; when nothing answers (a
  standalone console) nothing reads stdout either, so it turns stdout off
  (`log::set_stdout_enabled`) rather than pay an IOP call per line. PCSX2 runs keep it whatever
  the boot profile, since HostFs answers; so does ps2link. PC always keeps it (D-54).
- **Log file** (`sys::fs::begin_log_file`, system.md §3): `user/ember.log`, or the name in
  `game::Config::log_file_name`. Opt-in through `game::Config::log_file` or `--log-file`.
  - *Buffering:* registered before `sys::boot`, it keeps lines in a 16 KiB boot buffer until
    `fs::init` mounts `user/`, so the file starts with the boot.
  - *Async:* from `fs::init` it copies every line into an `Appender` (32 KiB halves, `Tag::Debug`;
    system.md §1.2), whose BackgroundWriter appends whole halves to the file off the main thread:
    a line costs main a copy (about 8 µs in PCSX2), not an open/append/close (about 23 ms on a
    console over USB, since FatFs persists data only on close). Lines dropped while both halves
    were taken are counted, and the next flush says how many bytes.
  - *Direct:* `fs::shutdown` drains and stops the appender, so the heap ledger check finds its
    memory back; the last lines ("Goodbye") are appended one by one, as before D-54.
  - The first failure turns it off. Fatal reports use `write_always`, so they reach it whatever the
    filters say, and its `flush` drains every appender (the frame log too) for up to 2 s. A crash
    on the writer's own thread skips the file rather than wait for a job that cannot finish.
  - Builds without logging (`EMBER_ENABLE_LOG` 0, Release) compile it out: `--log-file` creates
    no file, and fatal reports there reach stdout and the screen only.
- **Debug link** and the **ImGui console**.

Crash reports (PS2, `ember::debug`, D-51, D-52). Four features, each behind its own switch, on in
Debug and Profile and off in Release unless the build overrides them (build.md §2.1):

| Switch | Header | What it does |
|---|---|---|
| `EMBER_ENABLE_EXCEPTION_HANDLER` | `engine/debug/crash.hpp` | libeedebug's level 1 vectors catch TLB, address, bus, reserved-instruction, coprocessor, overflow and trap exceptions. The handler copies the registers at exception level, then resumes the faulting thread in the report on a 16 KiB stack of its own; a fault in the report retries it without the unwind. |
| `EMBER_ENABLE_CALLSTACK` | `engine/debug/callstack.hpp` | `capture_callstack()` and `log_callstack()`: the call sites above the caller, innermost first, by MIPS prologue scanning (`engine/debug/mips_unwind.hpp`). |
| `EMBER_ENABLE_DEBUG_SCREEN` | `engine/debug/screen.hpp` | `debug::screen`: 64x22 characters of an 8x8 font in a private frame buffer, with no renderer. `begin()` resets every path into the GS first (DMA, VIF1, VU1, GIF), so it works after the renderer wedged. A game may use it for a last message. |
| `EMBER_ENABLE_GPU_DUMP` | `engine/debug/gpu.hpp` | The graphics path dumps. Every renderer wait on the path gives up after a second and calls `report_stall()`; a crash report adds the registers, and the rest when they show the path busy. |

With the switches off, the headers' functions are empty inline stubs and nothing is linked.
`debug::install_crash_handlers()` runs first in `game::run` and the test runner. A report comes
from `fatal_error`, a failed `EMBER_VERIFY`/`EMBER_ASSERT`, or an exception:

```
[EMBER] FATAL core: EE CPU EXCEPTION: Trap (cause 13), thread 1 (main)
[EMBER] FATAL core: EPC 0x00140fc0  BadVAddr 0x00000000  Status 0x70030c13
[EMBER] FATAL core: ra  0x00141010  sp 0x01ffe910  fp 0x00189700  gp 0x00166e70   (and a0-a3, v0-v1)
[EMBER] FATAL core: call stack, innermost first:
[EMBER] FATAL core: #0 0x00140fc0
[EMBER] FATAL core: #1 0x00141008
[EMBER] FATAL core: crash report end
```

- Every line goes through `log::write_always`, so it reaches every enabled sink (stdout, the log
  file, drained at once). The last line is
  always `crash report end`, also without the switches. A crash on another thread suspends main
  after the log, so its next frame cannot draw over the report. The report then shows in red on
  the debug screen, and the thread sleeps for good.
- A frame is a call instruction (the return address - 8), so `addr2line` names the calling line.
  `ember-run` resolves every report against the ELF that ran and writes `crash.txt` beside the run
  (tools.md).
- **The unwinder.** It scans back from the pc to the first negative `addiu $sp` that has a `$ra`
  spill, then reads that frame. It never guesses: it stops at a frame sized from a register, a
  `$ra` slot outside RAM, or a return address outside our code. An exception can strike where no
  frame exists, in a leaf function or a shrink-wrapped path. There the live `$ra` decides: when
  the call at `$ra - 8` is a `jal` to the faulting function, the caller is that call (`walk_fault`).
  Captures are `always_inline` and keep the walker's call from being a tail call: a sibling call
  leaves the capturing function without a `$ra` spill, and the walk could not decode it.
- Ported from quake2-ps2's `exception_handler`, `stack_trace` and `scr_print`, with
  doom3-bfg-ps2's fatal-error report and GS path reset (reuse.md).
- **Unwinding through `noreturn`.** A caller's frame is decoded from its call instruction, not its
  return address: a call that ends a `noreturn` function (`report_stall`'s into `fatal_error`)
  returns to the first instruction of the next function.

**Graphics path dumps** (`ember::debug::gpu`, quake2-ps2's `pipeline_dump`). A dump reads, in order:

1. The registers, raw and decoded:
   - D1/D2 CHCR, MADR, QWC and TADR;
   - VIF1 STAT, CODE, ERR, MARK, BASE, OFST, TOPS, TOP and ITOP;
   - VPU-STAT;
   - GIF STAT, TAG and P3TAG (read with the GIF paused);
   - GS CSR.
2. The VIF1 chain around `D1_TADR`. This is the qwords there, then the trail of tags from qword 0, with each VIFcode
   decoded and each DIRECT's GIF packet followed to its end.
3. The renderer's `describe_vu1`, which says:
   - which program it started last;
   - the batch head;
   - whether the program's XGKICK packet ends with EOP.
4. All 16 KiB of VU1 data memory as hex, read once into a snapshot so every part agrees.

The decoders (`engine/debug/gpu_decode.hpp`) are pure and tested on both platforms. Three lines answer most stalls:

| Line | What it means |
|---|---|
| `VIF1_STAT VEW=1` | VIF1 waits on a microprogram that is not ending; `VPU_STAT VBS1=1` confirms VU1 is still running. |
| `GIF_STAT OPH=1` with its `APATH` | A GS packet has not reached EOP on that path. |
| `D1_CHCR STR=1` | The chain itself has not finished. |

`samples/crash-test --crash gif-stall|vu-stall` sends both kinds of stall through the renderer.

## 3. Memory (`ember::mem`)

The general heap is a port of doom3-bfg-ps2's `docs/plans/HEAP_ALLOCATOR.md` design. That
allocator replaced dlmalloc and recovered 3.1 MB of overhead. On top of it sits the
defragmenting streaming heap that doom3-bfg-ps2 designed but never built.

```
EE RAM ─────────────────────────────────────────────────────────────────────────────
│ ELF ... _end │ .bootdata (IRX, held until released) │ large tier (TLSF) ──▶ gap ◀── small tier pages │ stack │
│              │ streaming heap (fixed region carved at boot, relocatable blocks; M9)                    │
```

```cpp
namespace ember::mem {
enum class Tag : u8 { Untagged, Core, Containers, Fs, Save, Input, Assets, Streaming, Renderer, DisplayList,
                      Textures, Models, Animation, Audio, Video, World, Physics, Net, Debug, ImGui,
                      Tests, Game, Count };
constexpr Tag kInvalidTag = Tag::Count;   // no tag (an out-parameter with nothing to name)

// Explicit type: no implicit integer conversions. Over-alignment must be requested.
enum class Alignment : u8 { Align8 = 8, Align16 = 16, Align64 = 64, Align128 = 128 };
constexpr Alignment kDefaultAlignment = Alignment::Align8;

void* alloc(usize bytes, Tag tag, Alignment alignment = kDefaultAlignment);   // fatal on OOM
void* try_alloc(usize bytes, Tag tag, Alignment alignment = kDefaultAlignment);
void  free(void* ptr);
template <typename T, typename... Args> T* create(Tag tag, Args&&... args);
template <typename T> void destroy(T* object);
template <typename T> using UniquePtr = std::unique_ptr<T, Deleter<T>>;
template <typename T, typename... Args> UniquePtr<T> make_unique(Tag tag, Args&&... args);
// A buffer of trivial elements (stacks, DMA staging), uninitialized; objects go in an Array.
template <typename T> UniquePtr<T> make_unique(Tag tag, usize count, Alignment alignment);  // T = U[]

template <typename T> union DeferredObject;   // static storage, constructed after enter_main()

// engine/mem/ledger.hpp. Without tracking, requested bytes are the backing bytes.
struct Stats { usize requested_bytes, backing_bytes, count, peak_requested_bytes, peak_backing_bytes; };
Stats total_stats();                      // every build
Stats tag_stats(Tag tag);                 // tracking builds; zeros otherwise
Stats libc_stats();                       // PS2: malloc and friends, kept apart from the tags
ArenaStats arena_stats();                 // committed, gap, small pages, largest free block, ...
LedgerSnapshot ledger_snapshot();         // live ledgers (total + per tag), no peaks
bool ledgers_equal(const LedgerSnapshot& before, const LedgerSnapshot& after, Tag* changed);
                                          // changed: first differing tag, kInvalidTag if only the total

void enter_main();                        // first call of every main; tagged alloc before it is fatal
usize release_boot_data();                // PS2: hands .bootdata to the heap after the IOP boot
void check_stack();                       // PS2 tracking builds: main stack overflow guard, per frame
usize stack_headroom();

class LinearArena {                       // bump allocator; frame scratch, load-time scratch
public:
    bool init(usize capacity, Tag tag);   // one Align128 block
    void* alloc(usize bytes, Alignment alignment = kDefaultAlignment);   // null when full
    void reset();
    void shutdown();
};

struct StreamHandle { u16 index; u16 generation; };
struct CompactStats { u32 blocks_moved; usize bytes_moved; usize largest_free; };
class StreamingHeap {                     // relocatable, defragmenting
public:
    bool init(void* base, usize bytes, u32 max_blocks);
    StreamHandle alloc(usize bytes, Alignment alignment, Tag tag);   // invalid on OOM → caller evicts
    void  free(StreamHandle handle);
    void* address(StreamHandle handle) const;  // stable until the next compact() unless pinned
    void* pin(StreamHandle handle);            // in-flight SIF DMA / IPU / long-lived refs
    void  unpin(StreamHandle handle);
    void  mark_used(StreamHandle handle, u32 frame);   // referenced by display-list chain 'frame'
    void  set_relocate_callback(StreamHandle handle, RelocateFn fn, void* user);
    CompactStats compact(u32 completed_frame, usize budget_bytes);  // at the frame fence
};
} // namespace ember::mem
```

### 3.1 General heap

Files: `engine/mem/allocator.{hpp,cpp}`, `allocator_small.cpp`, `allocator_large.cpp` (the portable
two-tier `mem::Allocator`, ported from doom3-bfg-ps2); `heap.cpp` (gating, ledgers, the
out-of-memory report); `ledger.{hpp,cpp}`; and one platform heap behind `engine/mem/backend.hpp`:
`engine/ps2/mem/heap.cpp` and `engine/pc/mem/heap.cpp` (D-31 style: shared declaration, a
definition per platform).

- **Boot (PS2).** The allocator takes all of sbrk's range in crt0's weak hook
  `_ps2sdk_memory_init()`, before libcglue and any constructor runs; nothing else calls `sbrk`.
  `.bootdata` (the embedded IRX modules) sits at the first page past `_end` in its own segment
  (D-35); the arena starts on it and holds it as its first block, untouched, until
  `release_boot_data()`. Its first 64 bytes are spare for that block's header. The main stack
  sits just above the arena.
- **Arena size.** `EMBER_MEM_ARENA_MB` (CMake cache variable, D-36) caps the arena: 32 MiB on
  PS2, 128 MiB on PC. A special build raises it without code changes, e.g. 128 for an emulated
  devkit (PCSX2 `ExtraMemory`).
- **PC (D-33).** `enter_main()` reserves one arena and the same allocator runs on it, so ledgers
  and behaviour match the console. ASan builds (`EMBER_ENABLE_ASAN`, pc-asan) allocate each block
  from the system instead, behind a header and a 16-byte guard that stay poisoned while the
  block lives: an underrun faults at the write, and ASan sees overruns, use after free and leaks
  per allocation.
- **C library and global new (D-34).** On PS2 every `malloc` entry point, newlib's reentrant
  `_r` variants included, and every `operator new`/`delete` form go to the heap: newlib's own
  malloc objects are never linked. C library allocations have their own ledger; `operator new`
  is `Tag::Untagged` and tracking builds name its first caller. PC leaves the process allocator
  to third-party code (glfw, MoltenVK, the Vulkan loader). In `engine/` and `samples/`,
  `ember-lint` rejects raw `new`/`delete`/`malloc`/`free` outside the mem module.
- **Alignment.** The default is 8, matching `__STDCPP_DEFAULT_NEW_ALIGNMENT__` on the EE.
  Anything stronger must be asked for: `Vec4`/`Mat4` owners use `Align16`; DMA, SIF and IPU
  buffers use `Align64`.
- **Small tier** (≤ 256 B). Headerless slots in 48 size classes (4–128 B in 4-byte steps,
  136–256 B in 8-byte steps) on 4 KiB pages carved down from the top of the arena. A free
  list is threaded through the free slots as u16 offsets. `free` tells the tiers apart with one
  bitmap test.
- **Large tier.** TLSF carved up from the bottom of the arena, with a 16-byte granule and an
  8-byte header (16 bytes with tracking on). Alignment of 32 and up is honoured by splitting
  off the leading gap.
- **Tracking builds** (`EMBER_ENABLE_MEM_TRACKING`, Debug). Each allocation's tag and requested
  size live in the allocator's own records (a `{tag, slack}` shadow per slot, a 16-byte block
  header). Freed memory is poisoned with `0xDEADBEEF` and fresh memory with `0xCDCDCDCD`, and
  the poison is checked on reuse. Double free, foreign free and use from a thread other than the
  heap's owner (`sys::current_thread_id()`, D-37) are all fatal. A failed check goes through
  the allocator's fault handler: `fatal_error` by default, a recording handler in unit tests, so
  every check is tested on both platforms. Stats: totals, per tag, and arena stats.
- **Ledgers.** Every test leaves the ledgers as it found them (the runner checks), and
  `game::run` checks at exit that every ledger is back where `main` started.
- Global `operator new` routes to `Tag::Untagged`, which logs a warning in tracking builds.
  Engine code allocates with an explicit tag.
- `DeferredObject<T>` holds globals that would otherwise allocate before `mem::enter_main()`.

### 3.2 Streaming heap

The streaming heap holds everything that streams: texture EE copies, models, animations,
world sections, collision and SFX bank staging. It is a fixed region carved out at boot.

**Allocation.** Blocks are addressed through handles. Owners resolve a handle to an address
when they use it, or pin it.

**Compaction.** `compact()` runs at the frame fence, within a byte budget per frame, and slides
movable blocks toward the bottom of the region. A block moves only when both hold:
- it is unpinned, and
- `last_used_frame < completed_frame`, meaning no display-list chain still in flight REFs it.

**After a move.** The heap calls `SyncDCache` on the destination range (DMA reads physical
memory). Then it calls the owner's relocate callback, which patches any cached absolute
addresses: REF tags inside cooked batches, texture image pointers, and the like.

**Pinning.** Pins cover asynchronous readers: SIF DMA from the loader, IPU input and output,
and IOP bank transfers.

**Out of memory.** `alloc` returns an invalid handle and the asset manager evicts by priority.
It is never fatal.

## 4. Containers and hashing

No container grows implicitly. Capacity is fixed at `init()` (or inline), so allocation happens at
known points. The headers are in `engine/containers/`, namespace `ember`.

```cpp
namespace ember {
// array.hpp: the same members on both. Array is move-only; FixedArray copies its live elements.
template <typename T> class Array;            // heap storage: bool init(u32 capacity, mem::Tag tag),
                                              // or Array(capacity, tag) (out of memory is fatal)
template <typename T, u32 N> class FixedArray;  // inline storage, trivially destructible when T is
//   push_back/emplace_back (Debug asserts when full), try_push_back -> bool, append(span) -> count,
//   pop_back, erase (ordered), erase_swap (O(1)), insert(index, value), resize, clear, find,
//   contains; operator[] asserts bounds; converts to std::span through begin()/end()/data()/size()
template <typename T, u32 N> class RingBuffer;  // N pow2; push_back, try_push_back, push_overwrite
                                                // (drops the oldest), pop_front/back, [i] from oldest
template <u32 N> class BitArray;    // set/clear/toggle/test, set_all/clear_all, count, any/none/all,
                                    // find_first_set/clear(from) -> N when none; tail bits stay 0
template <u32 N> class FixedString; // N bytes with the NUL, u16 length; assign/append/format/
                                    // append_format return false when cut (truncated() stays set)
class IntrusiveListNode;            // embed one per list; a copy starts unlinked
template <typename T, IntrusiveListNode T::*Member> class IntrusiveList;   // no allocation; validate()
template <typename K, typename V, typename H = Hash<K>>
class HashMap;            // open addressing, linear probing, pow2 slots, backward-shift erase;
                          // init(max_elements, tag) keeps max_elements <= 3/4 of the slots;
                          // insert (overwrites), try_insert -> nullptr when full, find, erase
template <typename T> struct Handle { u32 value = 0; };   // index:20 | generation:12; 0 is invalid
template <typename T> constexpr Handle<T> kInvalidHandle{};
template <typename T> class Pool;   // fixed capacity from mem::alloc; create (asserts when full),
                                    // try_create, destroy, get -> nullptr when stale, handle_of
template <typename K> struct Hash;  // u32 hash: fmix for integers, enums, pointers; specialized for
                                    // StringId and Handle<T>

// engine/hash.hpp
constexpr u32 fnv1a32(std::string_view text, u32 hash = kFnv1a32Basis);   // pass a result to continue
constexpr u64 fnv1a64(std::string_view text, u64 hash = kFnv1a64Basis);
u32 fnv1a32_bytes(const void* bytes, usize length, u32 hash = kFnv1a32Basis);
u64 fnv1a64_bytes(const void* bytes, usize length, u64 hash = kFnv1a64Basis);
constexpr u32 hash_u32(u32 value);                       // murmur3 fmix32
constexpr u64 hash_u64(u64 value);                       // murmur3 fmix64

// engine/string_id.hpp
struct StringId { u32 value = 0; /* fnv1a32 of the name; 0 = none */ };
consteval StringId literals::operator""_sid(const char* text, usize length);   // "Transform"_sid
StringId register_string_id(std::string_view text);     // hashes; Debug: records the name
const char* string_id_name(StringId id);                // Debug: the name; otherwise nullptr
} // namespace ember
```

Hashing notes:
- FNV-1a 32 is also the checksum of the cooked formats, so the Rust tools must match it bit for
  bit; `hash_tests.cpp` pins the published FNV test vectors.
- The EE has no 64-bit multiply (no `dmult`): `fnv1a64` and `hash_u64` call libgcc's
  `__muldi3` there. Use them for 64-bit ids computed at load or cook time, not per frame.
- **StringId names (Debug only).** `register_string_id()` records each name in a fixed static
  table (2048 names, 32 KiB of text; no heap). Two different names with the same hash are a
  `fatal_error`, so collisions surface in Debug rather than aliasing silently. A full table
  warns once and stops recording. Profile and Release keep no names. `_sid` literals are hashed
  at compile time and are known by name only once the same text is registered.

Container notes:
- **Full is a Debug assert** (D-38). `push_back`/`insert`/`create` on a full container assert in
  Debug and are unchecked in Profile/Release, like every per-frame check (D-13). Callers that can
  recover use `try_push_back`, `try_insert` or `try_create`. `init()` returns false when out of
  memory; the `(capacity, tag)` constructors make that fatal, like `mem::alloc`.
- **Trivial types take the cheap paths** at compile time: `memcpy`/`memmove` for trivially copyable
  elements, no destructor loops for trivially destructible ones, and `resize()` leaves trivially
  default-constructible elements uninitialized.
- **HashMap** keeps each entry's 32-bit hash beside it (0 marks an empty slot; a key hashing to 0 is
  stored as 1), so probes compare a word before the key and erase finds each entry's home slot
  without rehashing. Hashes, keys and values are three arrays in one allocation.
- **Pool** generations run 1 to 4095 per slot with a separate live flag, so no handle is ever 0. A
  slot reused 4095 times wraps, and a handle that old would match again.
- **IntrusiveList** checks the invariants each operation relies on in assert builds (the node is
  unlinked or belongs to this list, its neighbours point back at it, the sentinel is consistent);
  tracking builds also assert `validate()`, a full walk, after every change.

Standard library policy:
- **Allowed:** `<algorithm>`, `<span>`, `<string_view>`, `<array>`, `<type_traits>`,
  `<utility>`, `<memory>` (`unique_ptr`), `<bit>`, `<new>`, `<cstdint>`, `<cstring>`,
  `<cstdarg>`.
- **Banned in engine code:** containers that allocate, iostreams, `<cmath>` (use `ember::math`),
  `<functional>` (`std::function`), `<thread>`/`<mutex>`. The PC `sys` layer is the only place
  that may use the threading headers, behind `ember::sys`.
- `ember-lint` enforces this list.

Compression (`engine/compression/compression.hpp`, `ember::compression`) is the one place that
includes miniz (the `ember_miniz` target, configured by `miniz_config/miniz_export.h`: raw
deflate/inflate and CRC-32 only, no malloc, `TDEFL_LESS_MEMORY`):
- `crc32(crc, bytes)` is zlib's CRC-32;
- `Deflater` (state about 164 KB on the EE, from the caller's tag at `init`) compresses a whole
  buffer, failing when the output does not fit, so a caller can keep only smaller results;
- `Inflater` (about 11 KB) inflates into a buffer of the exact expected size, fed in pieces of any
  size or all at once, and rejects short, long or corrupt streams.
Save storage uses it now (system.md §4), packages later.

## 5. Math

The math module is in `engine/math/`; `engine/math/math.hpp` includes all of it. Types and the
vector, matrix and geometry operations are in `namespace ember`. The scalar functions that replace
`<cmath>` are in `ember::math`.

```cpp
namespace ember {
struct Vec2 { f32 x, y; };                        // operator[]
struct Vec3 { f32 x, y, z; };                     // 12 B storage type, unaligned; operator[]
struct alignas(16) Vec4 { f32 x, y, z, w; };      // one qword; operator[]
struct alignas(16) Quat { f32 x, y, z, w; };      // Quat::identity(); operator[]
struct alignas(16) Mat4 { Vec4 rows[4]; };        // row-major, row vectors: v' = v * M; Mat4::identity()
struct Aabb { Vec3 min, max; };                   // Aabb::empty() is inside out
struct Sphere { Vec3 center; f32 radius; };
struct Plane { Vec3 normal; f32 d; };             // dot(normal, p) + d >= 0 is in front
struct alignas(16) Frustum { Vec4 nx[2], ny[2], nz[2], d[2]; };   // six planes, transposed (below)
struct Color { u8 r, g, b, a; };                  // alpha in the native scale: kColorAlphaOpaque is 0x80 (GS) / 0xFF (PC) (D-27)
struct Rgb555 { u16 bits; };                      // 5:5:5 + alpha bit 15: the GS's PSMCT16 texel, the save icon's
                                                  // from_rgb/from_color truncate to 5 bits; r()/g()/b() widen back

namespace math {                                   // scalar.hpp
constexpr f32 kPi, kTwoPi, kHalfPi;                // bit patterns, rounded to nearest on both platforms
constexpr f32 kFloatMax, kFloatMin;                // the IEEE limits (the EE's own maximum is 0x7FFFFFFF)
f32 sqrt(f32 x);  f32 rsqrt(f32 x);  f32 abs(f32 x);  f32 min(f32, f32);  f32 max(f32, f32);   // sqrt.s rsqrt.s abs.s min.s max.s
f32 clamp(f32 x, f32 lo, f32 hi);  f32 saturate(f32 x);  f32 lerp(f32 a, f32 b, f32 t);
f32 floor(f32);  f32 ceil(f32);  f32 trunc(f32);  f32 round(f32);  f32 fmod(f32 x, f32 y);
f32 sin(f32);  f32 cos(f32);  void sincos(f32 x, f32* s, f32* c);  f32 tan(f32);
f32 atan(f32);  f32 atan2(f32 y, f32 x);  f32 asin(f32);  f32 acos(f32);
f32 exp(f32);  f32 log(f32);  f32 pow(f32 x, f32 y);
f32 deg_to_rad(f32);  f32 rad_to_deg(f32);  bool is_finite(f32);  u32 bits_of(f32);  f32 float_from_bits(u32);
} // namespace math
#define EMBER_ASSERT_FINITE(value)                 // PC Debug only; nothing on the PS2

// vector.hpp: + - * / per component, dot, cross, length, distance, normalize, min/max/abs, to_vec4, xyz
Vec3 lerp(const Vec3& a, const Vec3& b, f32 t);              // PS2: VU0
void lerp_to(Vec4* out, const Vec4& a, const Vec4& b, f32 t); // PS2: VU0; out may alias a or b
// quat.hpp: from_axis_angle, operator* (a, then b), conjugate, normalize, rotate, nlerp, slerp, to_mat4
// matrix.hpp
Mat4 operator*(const Mat4& a, const Mat4& b);    // a, then b. PS2: VU0
Vec4 transform(const Vec4& v, const Mat4& m);    // PS2: VU0
Vec4 project(const Vec3& p, const Mat4& m);      // { p, 1 } * m, w kept. PS2: VU0
Vec3 transform_point(const Vec3& p, const Mat4& m);  Vec3 transform_direction(const Vec3& d, const Mat4& m);
Mat4 translation(const Vec3&);  Mat4 scaling(const Vec3&);  Mat4 rotation_x/y/z(f32 radians);
Mat4 trs(const Vec3& t, const Quat& r, const Vec3& s);  Mat4 transpose(const Mat4&);  Mat4 inverse_affine(const Mat4&);
Mat4 look_at(const Vec3& eye, const Vec3& target, const Vec3& up);
Mat4 perspective(f32 fov_y, f32 aspect, f32 near_z, f32 far_z);   // the platform's depth range (D-39)
// geometry.hpp: expand, merge, center, extents, contains, overlaps, transform_aabb, signed_distance,
// plane_from_points, plane_from_point_normal, extract_frustum, frustum_plane
bool frustum_cull(const Frustum& frustum, const Aabb& box);       // true = outside. PS2: VU0
bool frustum_cull(const Frustum& frustum, const Sphere& sphere);
bool cull_back_facing(const Vec4& eye, const Vec4& v0, const Vec4& v1, const Vec4& v2);   // PS2: VU0
} // namespace ember
```

- **Conventions.**
  - Matrices are row-major and vectors are rows: `v' = v * M`, so `a * b` applies `a` first and a
    transform chain reads model × view × projection. This keeps the VU0 assembly ported from
    doom3-bfg-ps2 as it is (decision D-4). PC shaders declare `row_major`.
  - Quaternions compose the same way: `to_mat4(a * b) == to_mat4(a) * to_mat4(b)`. That is the
    reverse of the raw Hamilton product, which `operator*` computes as `hamilton(b, a)`.
  - Rotations are right-handed: positive angles turn counter-clockwise looking down the axis.
    View space looks down −z.
- **Projection (D-39).** `perspective` maps to each platform's clip convention, with larger depth
  meaning closer on both:
  - PS2: z/w = +1 at the near plane and −1 at the far plane. This matches VCLIP's |w| tests and the
    GS's GREATER_EQUAL depth test.
  - PC: reversed-Z, z/w = 1 at near and 0 at far (Vulkan, GREATER).
  - NDC +y points down the screen on both, as the GS's and Vulkan's origins are top-left.
  - The GS guard band (the screen at ±width/4096) is a renderer frame constant (rendering.md), not
    part of the matrix.
- **VU0 macro mode.**
  - Used for 4×4 products, transforms, the Vec3/Vec4 lerps, the box frustum test and the back-face
    test.
  - `math::backend` names the implementation: `engine/ps2/math/vu0.hpp` on the PS2, the scalar
    `engine/math/reference.hpp` elsewhere.
  - The reference performs VU0's operations in VU0's order (GCC never fuses `a*b + c` on the
    EE), and the PS2 tests (`math/vu0_tests.cpp`) compare the two on seeded random inputs:
    - the cull verdicts must agree exactly;
    - arithmetic is compared in ulps of the sum of the terms' magnitudes, because VU0's and the
      FPU's multipliers do not round alike. In PCSX2, 61-96% of results are bit-identical and the
      worst is 2.1 such ulps (matrix product); the tolerance is 4. Each run logs these numbers, and
      the hardware's are recorded at the M1 gate.
  - Small vector operations stay scalar: GCC keeps them in FPU registers, and a VU0 round trip
    through memory would lose that.
- **Frustum.** `extract_frustum` takes a view-projection matrix (Gribb and Hartmann) and produces
  unit normals facing inwards, in the order left, right, bottom, top, near, far.
  - The planes are stored transposed, four per qword, so VU0 tests four at once with seven
    multiply-accumulates. Planes 6 and 7 are padding that always passes.
  - `frustum_cull(box)` is the center-extents test `n·c + d + |n|·e < 0` against each plane. It is
    exact for the planes, so a box beyond a corner can survive.
- **Same code on both platforms (D-5).**
  - `sin`, `cos`, `atan2` and the rest are the Cephes single-precision schemes, ported from
    doom3-bfg-ps2 or written to match. PC and PS2 run the same polynomials.
  - Results are still not bit-identical:
    - the EE rounds by truncation;
    - the EE compiler also rounds decimal float literals toward zero (`0.1f` is `0x3DCCCCCC`
      there). Constants that must match exactly are therefore bit patterns (`kPi`,
      `math::float_from_bits`).
  - `-ffp-contract=off` (D-40) keeps a PC from fusing `a*b + c`, so both platforms round the same
    operations.
- **EE FPU.**
  - It has no Inf or NaN. Its format uses exponent 255 for ordinary numbers, so its largest float
    is `0x7FFFFFFF`, about 6.8e38.
  - Division by zero saturates to that maximum. Denormals flush to zero.
  - The PC versions copy the edge cases that are cheap to copy:
    - `sqrt(x)` is `sqrt(|x|)`;
    - `rsqrt(0)` saturates;
    - `exp` saturates to `kFloatMax` and flushes below `kFloatMin`;
    - `log(0)` is `-kFloatMax`.
  - So `normalize(zero)` is zero on both platforms. PC Debug builds assert finiteness at API
    boundaries (`EMBER_ASSERT_FINITE`).
- **Accuracy.** Error against the correctly rounded result, in ulps, or in units of 2^-24 near zero.
  - The numbers are the worst over each function's golden table in `math/scalar_tests.cpp`. The PC
    sweep against libm over 20,001 points agrees within one ulp more.
  - Each run logs its worst errors; the hardware column is filled in at the M1 gate.
  - `pow` is `exp(y·log x)`: log's error is multiplied by |y·ln x|, so its tolerance is
    2 + 2·|y·ln x| ulps.

| Function | PC | PCSX2 | Hardware | Tolerance |
|---|---|---|---|---|
| `sin`, `cos` | 1 | 1 | | 2 |
| `tan` | 2 | 2 | | 4 |
| `atan`, `atan2`, `asin`, `acos` | 1 | 1 | | 2 |
| `exp` | 0 | 1 | | 2 |
| `log` | 1 | 1 | | 2 |
| `pow` | 8 | 14 | | 2 + 2·\|y·ln x\| |
| `sqrt` | 0 | 0 | | 1 |
| `rsqrt` | 1 | 1 | | 2 |

## 6. JSON (`ember::json`) and float conversion

JSON carries configuration files, debug-link messages (JSON-RPC 2.0), smoketest manifests and tool
interchange. The module is in `engine/json/` (`json.hpp` includes all of it). Its number text goes
through the core float conversion in `engine/float_conv.hpp`.

### 6.1 Float conversion (`engine/float_conv.hpp`)

```cpp
namespace ember {
constexpr u32 kMaxFloatChars = 24;
u32  format_f32(f32 value, char* out, u32 capacity);  // shortest text that parses back to the same bits
bool parse_f32(std::string_view text, f32* out);      // correctly rounded (nearest, ties to even)
bool parse_s64(std::string_view text, s64* out);      // JSON integers; false when malformed or out of range
bool parse_u64(std::string_view text, u64* out);
}
```

- **Why its own.** `strtod`, `strtof` and `printf("%f")` go through `double`, which the EE does in
  software. ember-lint's `float-conv` rule flags the C parsers.
- **How.** An exact decimal of up to 128 digits, shifted by powers of two with u32 arithmetic
  only. This is the scheme Plan 9 and Go's `strconv` use, written fresh (D-41).
  - Parsing rounds to nearest, ties to even.
  - Formatting picks the shortest digits that parse back to the same bits, the nearer of the two
    candidates first. It computes the float's rounding interval (halfway to each neighbour) once
    as two more exact decimals and walks the three sets of digits in a single pass, so it never
    parses to check. The interval ends where parsing starts to saturate or flush, so the text
    never relies on either.
- **The same bits on both platforms.** The result never touches the FPU, so a PC and the PS2 read
  and write identical values. Float literals in source differ: the EE compiler rounds them toward
  zero. A digest test checks 20,000 values against an exact model on both platforms.
- **Syntax** is JSON's number grammar only: no `+`, no hex, no `inf` or `nan`, no leading zeros.
- **Range** follows the EE on both platforms:
  - above the IEEE maximum, parsing saturates to ±`math::kFloatMax`;
  - below the smallest normal float, it gives zero, as the EE flushes denormals.
- **Output.** Fixed notation for 1e-5 ≤ |x| < 1e9 (`0.1`, `1.5`, `16777216`, with no `.0` on
  integers), scientific otherwise (`1e+30`, `2.5e-07`). `-0` keeps its sign.
  - A PC's Inf and NaN print as `inf`, `-inf` and `nan`, for logs only.
  - The test framework prints floats with it (`0.1 (0x3dcccccd)`).

### 6.2 JSON

```cpp
namespace ember::json {
constexpr u32 kMaxDepth = 128;
enum class Event : u8 { BeginObject, EndObject, BeginArray, EndArray, Key, String, Number, Bool, Null, End, Error };
struct Options { bool allow_comments = false; bool allow_trailing_commas = false; };
struct Error { u32 line; u32 column; const char* message; };

class Reader {                                     // pull parser: no allocation, no recursion
    explicit Reader(std::string_view text, const Options& options = {});
    Event next();
    std::string_view raw() const;                  // a string's escaped text, or a number's text
    bool has_escapes() const;  bool unescape(std::span<char> out, std::string_view* result) const;
    bool boolean() const;
    bool to_f32(f32*) const;  bool to_s32(s32*) const;  bool to_u32(u32*) const;  bool to_s64(s64*) const;  bool to_u64(u64*) const;
    void skip();                                   // after Key or Begin*: past that value
    u32 depth() const;  const Error& error() const;
};

class Value {                                      // a DOM node
    Type type() const;  bool is_object() const; ...
    bool as_bool(bool fallback) const;  f32 as_f32(f32 fallback) const;  u32 as_u32(u32 fallback) const; ...
    std::string_view as_string(std::string_view fallback = {}) const;
    const Value& operator[](std::string_view key) const;   // missing: the shared null Value
    const Value& operator[](u32 index) const;
    u32 size() const;  std::string_view key() const;  std::string_view text() const;
    // range-for over children
};
class Document {
    static usize required_bytes(std::string_view text, const Options& options = {});
    bool parse(std::string_view text, mem::LinearArena* arena, const Options& options = {});
    const Value& root() const;  const Error& error() const;
};

struct WriterOptions { bool pretty = false; u32 indent = 2; };
class Writer {                                     // into a caller's buffer
    explicit Writer(std::span<char> buffer, const WriterOptions& options = {});
    void begin_object();  void end_object();  void begin_array();  void end_array();
    void key(std::string_view);  void string(std::string_view);  void number(f32 / s32 / u32 / s64 / u64);
    void boolean(bool);  void null();
    bool ok() const;  bool overflowed() const;  std::string_view text() const;
};
}
// config: document.root()["window"]["width"].as_u32(640): a missing key or wrong type gives the fallback
```

- **Reader** (D-41).
  - Grammar: strict RFC 8259, with a top-level value of any type. `allow_comments` (`//` and
    `/* */`) and `allow_trailing_commas` are for hand-edited configs; tools and the debug link stay
    strict.
  - Strings: bytes ≥ 0x20 pass through (UTF-8 is not validated). `\u` escapes and surrogate pairs
    decode to UTF-8, and a lone surrogate is an error.
  - Numbers keep their text, so 64-bit asset ids stay exact.
  - Nesting deeper than 128 is an error, tracked in a `BitArray`.
  - The first error is final, with its line and column. The input need not end in NUL: every read
    is bounds-checked, and the pc-asan tests use exact-size heap blocks.
- **Document.**
  - Built on the Reader with an explicit parent stack.
  - Strings, keys and number text are copied, unescaped, into the caller's `LinearArena`, so the
    source can be freed after `parse`. `arena.reset()` frees the document.
  - `required_bytes` repeats `parse`'s allocations, so the arena can be sized exactly (memory.md).
    A too-small arena fails `parse` cleanly.
  - Children are a linked list: lookups walk them, which suits config-sized files. Duplicate keys
    keep the first.
- **Writer.**
  - Commas, colons and indentation are the writer's.
  - Misuse (a value without a key, unbalanced ends, a second top-level value) is an
    `EMBER_ASSERT`.
  - Running out of buffer sets `overflowed()`, which stays set. The buffer always holds a
    NUL-terminated prefix.
  - Floats use `format_f32`; a non-finite float (PC only) asserts and writes `null`.
  - Strings escape `"`, `\` and control characters.

## 7. Time and profiling

### 7.1 Clocks (`engine/time/time.hpp`, `ember::time`)

```cpp
namespace ember::time {
u64 now();                        // monotonic, never wraps
constexpr u64 kTicksPerSecond;    // PS2 147,456,000 (bus clock); PC 1,000,000,000
u32 cycles();                     // cheap, wraps: subtract as u32
constexpr u32 kCyclesPerSecond;   // PS2 294,912,000 (EE clock); PC 1,000,000,000

f32 ticks_to_seconds(u64);  f32 ticks_to_ms(u64);  u64 ms_to_ticks(u32 ms);
f32 cycles_to_us(u32);      f32 cycles_to_ms(u32);
}
```

There are two clocks because the PS2 has no single counter that is both cheap and wide (D-42):

| | `now()` | `cycles()` |
|---|---|---|
| PS2 source | ps2sdk's T2 system time (`GetTimerSystemTime`) | COP0 Count (`mfc0 $9`), inline |
| Resolution | 1.74 µs (T2 counts every 256th bus tick) | 3.4 ns |
| Range | 64 bits, never wraps | wraps every 14.6 s |
| Cost | interrupts off and on, uncached timer reads | one instruction |
| Where | any thread; not an interrupt handler | anywhere, handlers included |
| PC | nanoseconds (CLOCK_UPTIME_RAW, CLOCK_MONOTONIC, QPC) | the low 32 bits of `now()`, wraps every 4.29 s |

- Use `now()` for wall time: frame pacing, timeouts, load times. Use `cycles()` for short spans:
  profiler markers and waits under a few seconds.
- The conversions divide by exact constants, so whole units convert exactly. They avoid the EE's
  64-bit libgcc calls: a u64 becomes f32 through its two u32 halves (u64 to f32 is a libgcc call,
  possibly through software `double`), and `ms_to_ticks` is a widening multiply. ps2sdk's
  `TimerUSec2BusClock` overflows at 30 s; `ms_to_ticks` is exact for every u32.
- ember-lint's `time-api` rule flags clock reads (`GetTimerSystemTime`, `clock_gettime`,
  `mach_absolute_time`, `QueryPerformanceCounter`) and ps2sdk's timer conversions outside
  `engine/ps2/time/` and `engine/pc/time/`; `<chrono>` and `<ctime>` are banned headers.
- `FrameInfo::dt` is not measured: gameplay runs on a fixed tick (overview.md §3, game.md).

### 7.2 Frame profiler (`engine/profile/frame_profiler.hpp`, `ember::profile`)

```cpp
namespace ember::profile {
constexpr u32 kMaxMarkers = 512, kMaxDepth = 32;
struct Marker { const char* name; u32 begin; u32 end; u8 depth; };   // cycles since the frame began
struct FrameView { u32 index; u32 cycles; u32 dropped; std::span<const Marker> markers; };
struct FrameStats { u32 frames; u64 total_cycles; u32 max_cycles; u32 max_index; };

class FrameProfiler final {
public:
    void begin_frame(u32 index);
    void end_frame();
    FrameView last_frame() const;      // the previous complete frame
    FrameView slowest_frame() const;   // a copy of the longest frame since reset_stats()
    const FrameStats& stats() const;
    void reset_stats();
};
FrameProfiler& frame_profiler();       // the one EMBER_PROFILE_SCOPE records into
void log_report(const FrameProfiler&); // stats and the slowest frame's scopes

#define EMBER_PROFILE_SCOPE(name)      // name: a string literal
}
```

- **Markers.** `EMBER_PROFILE_SCOPE("render")` records when its scope began and ended, in
  `time::cycles()` since `begin_frame`, and its nesting depth. Markers are kept in the order they
  began, which with the depths is the call tree.
- **Names are string literals**, not StringId: Profile builds keep no StringId names (D-32), and
  a literal costs nothing. The macro rejects anything else at compile time (D-42).
- **Double-buffered.** `last_frame()` is the previous complete frame and stays valid while the
  next one records. The profiler also keeps frame-time stats and a copy of the slowest frame,
  made only when the maximum moves. Call `reset_stats()` at the phase to measure (after loading).
- **Limits.**
  - Past `kMaxMarkers` markers in a frame, or `kMaxDepth` levels, markers are counted as
    `dropped` and not recorded; the children of a dropped scope are dropped too.
  - Scopes outside `begin_frame`/`end_frame` (init, loading) record nothing.
  - A scope still open at `end_frame` is a Debug assert; otherwise it ends with the frame.
  - A frame longer than `cycles()`'s wrap (4.29 s on a PC, as under a debugger; 14.6 s on the
    PS2) reads short.
- **Threads.** Main thread only until M2's threads: a Debug assert checks that markers come from
  the thread that called `begin_frame`. M2 decides per-thread recording.
- **Storage.** No allocation: the global profiler is a `constinit` object in .bss holding three
  frames of markers (24 KiB on the PS2, 36 KiB on a PC).
- **Cost.** A scope is two `cycles()` reads, a marker store and a stack push and pop, plus calls
  GCC keeps out of line at `-O3`. Measured by `FrameProfiler.CostPerScope`: 19 ns on an
  Apple-silicon Mac (pc-profile), most of it the two clock reads; 45 EE cycles (152 ns) in PCSX2
  (ps2-profile), 471 ns in ps2-debug. PCSX2 charges per instruction and has no cache, so the
  console figure is an M1 hardware-run item.
- **Compile-out.** With `EMBER_ENABLE_PROFILER` 0 (Release) the classes are empty stubs and the
  macro compiles to nothing; it still accepts only a string literal, so Release cannot break what
  Profile builds.
- **The game loop** opens a frame per iteration with `update`, `render` and `present` scopes, and
  in profiler builds logs the report after `Ran N frames` (game.md):

  ```
  [EMBER] info game: Ran 120 frames
  [EMBER] info core: Frames: 120, mean 16724 us, max 44431 us (frame 0)
  [EMBER] info core: Slowest frame 0: 44431 us, 3 markers, 0 dropped
  [EMBER] info core:   update 40561 us
  [EMBER] info core:   render 1 us
  [EMBER] info core:   present 3868 us
  ```

### 7.3 Frame log (`engine/profile/frame_log.hpp`)

```cpp
namespace ember::profile {
class FrameLog {                                   // Debug and Profile; an empty stub in Release
    bool start(const char* path, u32 buffer_kib, u32 first_frame);
    void end_frame(const FrameView& frame);        // game::run, after FrameProfiler::end_frame
    void note(const char* text);                   // a marked point between frames
    void counter(const char* name, u32 value);     // this frame's value; a string literal
    void stop();                                   // End record, drained, memory freed
};
FrameLog& frame_log();
#define EMBER_PROFILE_COUNTER(name, value)         // nothing in Release (value not evaluated)
}
```

- **Turning it on:** `--frame-log user/frames.eflg` (`--frame-log-kib N` per buffer half, 64 by
  default). `game::run` starts it after `Game::init`, writes a row after every frame, and stops it
  after the loop, before the ledger check.
- **Binary rows, no text on the EE** (D-54). A row is the frame's index and cycles, its flags (a
  flush started, the writer or a loader busy at its end) and a copy of its markers and counters
  with names replaced by ids; a name is written once, the first time its pointer appears. Rows go
  through an `Appender` (system.md §1.2), so a flush never stalls the frame it lands in, unlike
  quake2-ps2's 64-frame dumps. Both halves taken means a `Lost` record and the bytes dropped, not a
  wait. The format is in the header's comment; `ember-prof` reads it (tools.md).
- **Size:** about 16 bytes a row plus 12 a marker and 8 a counter: about 15 KiB/s at 60 fps with
  20 markers, so a 64 KiB half flushes every few seconds.

Later (M5):

```cpp
namespace ember::profile {
class GpuSampler;  // PS2: splits the EE's GPU waits into VU, GS, DIRECT, VIF and tail from
                   // VPU-STAT, VIF1_STAT, GIF_STAT and D1_CHCR (doom3's renderer/dma.cpp)
}
```

- The ImGui profiler window shows `last_frame()` live.
- Frame logs are analysed offline by `ember-prof` ([tools.md](tools.md)): `summary` and `csv`
  today; comparisons between runs and cost fits later.
