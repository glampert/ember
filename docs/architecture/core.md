# Core Library

The core library sits at the top level of `engine/` and is shared by every platform. It lives
in `namespace ember`, with a few sub-namespaces: `log`, `mem`, `math`, `json`, `profile` and
`test`. See [overview.md](overview.md) for the layering.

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

Log sinks:
- **stdout:** reaches PCSX2's `emulog.txt`, or the ps2client console.
- **Log file:** opens, appends and closes on every line, because FatFs only persists data on
  close. This costs about 23 ms per line on USB, so it is opt-in.
- **Debug link** and the **ImGui console**.

Fatal error screen (PS2): it resets the GS paths, then prints the message and a stack trace
with a built-in font. Ported from doom3-bfg-ps2's `scr_print`, `crash_report` and
`stack_trace` (libeedebug exception handlers). Addresses are symbolized on the host by
`ember-run`.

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
enum class Tag : u8 { Untagged, Core, Containers, Fs, Assets, Streaming, Renderer, DisplayList,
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

## 5. Math

```cpp
namespace ember {
struct Vec2 { f32 x, y; };
struct Vec3 { f32 x, y, z; };                     // 12 B storage type, unaligned
struct alignas(16) Vec4 { f32 x, y, z, w; };
struct alignas(16) Quat { f32 x, y, z, w; };
struct alignas(16) Mat4 { Vec4 rows[4]; };       // row-major, row vectors: v' = v * M
struct Aabb { Vec3 min, max; };
struct Sphere { Vec3 center; f32 radius; };
struct Plane { Vec3 normal; f32 d; };
struct alignas(16) Frustum { Vec4 planes[6]; };
struct Color { u8 r, g, b, a; };                 // alpha in the native scale: kColorAlphaOpaque is 0x80 (GS) / 0xFF (PC) (D-27)

namespace math {
constexpr f32 kPi = 3.14159265f;
constexpr f32 kTwoPi = 6.28318531f;
EMBER_FORCEINLINE f32 sqrt(f32 x);   // PS2: sqrt.s;  PC: __builtin_sqrtf
EMBER_FORCEINLINE f32 rsqrt(f32 x);  // PS2: rsqrt.s
EMBER_FORCEINLINE f32 abs(f32 x);    // PS2: abs.s
EMBER_FORCEINLINE f32 min(f32 a, f32 b);  EMBER_FORCEINLINE f32 max(f32 a, f32 b);   // min.s / max.s
EMBER_FORCEINLINE f32 clamp(f32 x, f32 lo, f32 hi);
f32 floor(f32 x);  f32 ceil(f32 x);  f32 fmod(f32 x, f32 y);
f32 sin(f32 x);  f32 cos(f32 x);  void sincos(f32 x, f32* s, f32* c);   // same polynomials on both platforms
f32 tan(f32 x);  f32 atan(f32 x);  f32 atan2(f32 y, f32 x);  f32 asin(f32 x);  f32 acos(f32 x);
f32 exp(f32 x);  f32 log(f32 x);  f32 pow(f32 x, f32 y);
} // namespace math

Mat4 operator*(const Mat4& a, const Mat4& b);    // PS2: VU0 macro mode (engine/ps2/math/vu0.hpp)
Vec4 transform(const Vec4& v, const Mat4& m);
Mat4 perspective(f32 fov_y, f32 aspect, f32 near_z, f32 far_z);   // PS2 variant scales NDC for the guard band
bool frustum_cull(const Frustum& frustum, const Aabb& box);       // PS2: VU0, 8 corners + mask AND
} // namespace ember
```

- **Conventions.** Matrices are row-major and vectors are rows: `v' = v * M`, so a transform
  chain reads model × view × projection. This keeps the VU0 assembly ported from
  doom3-bfg-ps2 and quake2-ps2 as it is (decision D-4). PC shaders declare `row_major`.
- **VU0 macro mode.** Used for 4×4 matrix products, transforms, frustum and bounds tests,
  joint matrix composition and back-face tests. GCC 15 syntax: `$vf` register prefixes, `"f"`
  constraints for floats, and fused instruction blocks to hide FMAC latency. Each routine is
  proven by an on-target test before it replaces scalar code.
- **Same polynomials on both platforms.** `sin`, `cos`, `atan2` and friends use the same
  approximations on PC and PS2, so host and target results stay close (decision D-5). Results
  are still not bit-identical, because the EE rounds by truncation.
- **EE FPU.** It has no NaN or Inf (`1/0` gives `FLT_MAX`), flushes denormals and truncates on
  rounding. Engine code never relies on Inf or NaN. Host debug builds assert finiteness at API
  boundaries, and tests compare with tolerances.
- **Constant folding.** `constexpr` float values fold under the host compiler's rounding, not
  the EE's. Golden values in tests come from target runs.

## 6. JSON (`ember::json`)

- `Reader`: SAX-style, no allocation, callbacks on events.
- `Document`: a DOM built in a `LinearArena`, for small files.
- `Writer`: writes into a caller-supplied buffer.
- Floats are parsed and formatted by Ember's own code. `strtod` and `%f` both go through
  `double`.
- Used for configuration files, debug-link messages, smoketest manifests and tool interchange.

## 7. Time and profiling

```cpp
namespace ember::sys {
u64 ticks();                 // PS2: COP0 Count (EE cycles, 294.912 MHz); PC: steady clock
f32 ticks_to_ms(u64 ticks);
}

namespace ember::profile {
#define EMBER_PROFILE_SCOPE(name)   /* stripped when !EMBER_ENABLE_PROFILER */
struct Marker { u32 begin; u32 end; StringId name; u8 depth; u8 thread; };
class FrameProfiler {        // per-frame marker ring, double-buffered
public:
    void begin_frame(u32 frame);
    void end_frame();
    std::span<const Marker> last_frame() const;
};
class FrameLog;              // FLOG rows kept in RAM, written to a file once (port of doom3 frame_log)
class GpuSampler;            // PS2: splits GS/VU wait time from VIF1_STAT / GIF_STAT / VPU-STAT
}
```

- Markers are shown live in the ImGui profiler window.
- Frame logs are analysed offline by `ember-prof` ([tools.md](tools.md)).
- `TimerUSec2BusClock` from ps2sdk overflows for intervals of 30 s or more; use the engine's own
  conversion.
