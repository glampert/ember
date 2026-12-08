---
paths:
  - "engine/**/*.hpp"
  - "engine/**/*.h"
  - "engine/**/*.cpp"
  - "engine/**/*.c"
  - "samples/**/*.hpp"
  - "samples/**/*.h"
  - "samples/**/*.cpp"
  - "cmake/**"
---

# C++ style and EE code generation

## Language and flags

- `-std=gnu++20 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-strict-aliasing`, plus
  `-fno-math-errno -fno-trapping-math -fno-signed-zeros`, `-ffunction-sections -fdata-sections`
  and `--gc-sections`. Errors are reported by return value, never by exception. No `dynamic_cast`
  or `typeid`.
- Strict `-Werror` set for engine code (`-Wall -Wextra -Wshadow -Wdouble-promotion -Wconversion
  -Wsign-conversion -Wformat=2 -Wundef -Wcast-align -Wnull-dereference -Wnon-virtual-dtor
  -Woverloaded-virtual -Wvla` and the GCC-only logic/duplicate warnings). `external/` and SDK
  headers come in through `-isystem`, so the set applies only to Ember's own code. Never add
  `-Wno-*` or `#pragma` suppressions to dodge a warning in engine code; fix the code.
- GCC-only warnings do not show on the Clang PC build. The EE compiler in LP64 mode
  (`-mabi=64`) stands in for a host GCC; without `-mabi=64` it is a 32-bit target. (doom3-bfg-ps2
  ps2-backend-cpp)
- Formatting is the root `.clang-format` (clang-format 23); run it on every changed file before
  committing (AGENTS.md, "Commits"). Every file opens with the standard
  `File:` / `Brief:` / `License:` banner.
- C++ headers use `.hpp`; `.h` is only for headers that C code also includes (the C-compatible
  EE↔IOP protocol headers such as `engine/ps2/audio/protocol.h`) and for third-party/SDK headers.
  Sources are `.cpp` (C++) and `.c` (C). Generated C++ headers follow suit (`<name>.vusl.hpp`).
  (decision D-25)
- Source files are case-sensitive on Linux CI and not on default macOS APFS: spell include paths
  exactly as on disk.
- Classes that are never derived from or that end an inheritance chain are always marked `final`.
- Consider deleting the copy ctor and assignment operator of classes that are not trivially copyable.
- Construct with braces, not parentheses: constructor initializer lists (`: m_size{ size }`,
  `: Base{}`), declarations (`Array<u32> items{ 16, mem::Tag::Core };`) and temporaries
  (`Tracked{ 5 }`, `std::string_view{ text, length }`). Braces reject the narrowing conversions
  that parentheses accept silently. Generic code that constructs a template parameter's type keeps
  parentheses, as the standard library does (`::new (slot) T(std::forward<Args>(args)...)`,
  `T copy(value)`): braces would pick a `std::initializer_list` constructor over the one meant and
  reject conversions the caller's types allow. ember-lint checks initializer lists (`paren-init`).

## Naming

- `snake_case`: namespaces, functions (file-local helpers included), variables, parameters.
- `PascalCase`: types (classes, structs, enums, unions, aliases) and scoped-enum constants, with
  no prefix (`Tag::Core`, `Level::Warning`).
- `kPascalCase`: `constexpr`/compile-time constants and unscoped-enum constants.
- `UPPER_CASE`: macros. Engine macros carry the `EMBER_` prefix.
- `m_` prefix for private/protected members; public members have no prefix.
- Pointers and references bind to the type: `Type* var`, `Type& var`.
- One engine namespace, `ember`; modules add sub-namespaces named after their folder minus the
  platform part (`ember::gfx::dma` is `engine/ps2/gfx/dma/`). Do not open a namespace per file;
  merge related code into the module's existing namespace.
- Merging namespaces can silently rebind names: an unqualified `shutdown()` binds to whichever
  subsystem function is nearest. Give functions distinct names (`init_command_buffer`,
  `init_vram`) and qualify when a sub-namespace shares a name with an outer one.
- Platform classes keep identical class and member names on PS2 and PC (decision D-12). A missing
  member is a compile error at the call site. Do not add virtuals or concepts for platform
  parity; virtuals are for rare dispatch such as `world::System`.
- Never name a variable, field or parameter `mips`: the EE compiler predefines it as `1`.
  (LESSONS_LEARNED ch. 4)
- File-local global variables are always prefixed with `s_` and `static` qualified, regardless
  of being already inside an anonymous namespace or not.
- Give the code room to breathe, avoid large tightly packed blocks, break code down into
  paragraphs with blank lines in between distinct blocks or sections withing a function.

## Macros and configuration

- Every `EMBER_*` configuration macro (`EMBER_PLATFORM_*`, `EMBER_BUILD_*`, `EMBER_ENABLE_*`) is
  defined to 0 or 1 by CMake, never left undefined. The one numeric setting, `EMBER_MEM_ARENA_MB`
  (D-36), is always defined too. Test with `#if`, never `#ifdef`/`defined()`;
  `-Wundef` turns a misspelled macro into an error. `ember-lint` enforces it.
- Platform dispatch headers (`engine/gfx.hpp`, `engine/sys.hpp`, ...) do `#if EMBER_PLATFORM_PS2` /
  `#elif EMBER_PLATFORM_PC` and include the platform header. Shared code includes the dispatch
  header, never `engine/ps2/...` or `engine/pc/...` directly.
- A platform class whose state can stay private may instead have one shared declaration
  (`engine/sys/window.hpp`, `engine/renderer/backend.hpp`) and a definition per platform `.cpp`
  that keeps its state there, so SDK/Vulkan headers never reach game code (decision D-31).
- Code specific to a PC rendering API lives only in `engine/pc/gfx/<api>/` and
  `engine/pc/renderer/<api>/` (Vulkan: `gfx/vk/`, `renderer/vk/`, shaders in
  `renderer/vk/shaders/`). Shared PC code reaches it under `#if EMBER_PC_RENDERER_VK`, the build's
  one selected API (decision D-45); no `<volk.h>` or `vk*` calls elsewhere.
- Prefer `constexpr` and templates to function-like macros. If a macro takes arguments,
  parenthesize every use of every parameter (ps2sdk's own macros bite on this; see
  ps2-platform.md).
- Never use `__attribute__((aligned))`; use `alignas(N)`.

## Includes and standard library

- Include style is `#include "ember/engine/..."` (decision D-7), with the checkout directory named
  `ember`. Group order: the file's own header, `ember/` headers, `external/` headers, ps2sdk or
  system headers, standard headers.
- Allowed standard headers: `<algorithm> <span> <string_view> <array> <type_traits> <utility>
  <memory>` (`unique_ptr` only) `<bit> <new> <cstdint> <cstring> <cstdarg>`.
- Banned in engine code: allocating containers (`std::vector`, `std::string`, `std::map`, ...),
  iostreams, `<cmath>` (use `ember::math`), `<functional>`, `<thread>`/`<mutex>`/
  `<condition_variable>`/`<semaphore>`/`<pthread.h>`/`<chrono>`. Only the PC `sys` layer may use
  threading headers, behind `ember::sys`, plus `engine/sys/thread.hpp`, whose PC classes hold the
  standard objects as members. `ember-lint` enforces the list.
- Files go through `ember::sys::fs` (`ReadFile`, `WriteFile`, `AsyncReader`; system.md §3): no
  `fopen`, `opendir`, `mkdir`, `std::remove`, `fio*`, `fileXio*`, libcdvd `sceCd*` or libmc
  `mc*` calls elsewhere (ember-lint `fs-api`). Saves go through `sys::save::SaveStorage`. Engine
  paths are mount-relative (`data/...`, `user/...`).
- Pads and keyboards go through `ember::sys::input` (`Pads`, `Keyboard`): no libpad `pad*` or
  libkbd `PS2Kbd*` calls outside `engine/ps2/sys/input/` (ember-lint `input-api`).
- Use Ember's containers (`Array`, `FixedArray`, `HashMap`, `Pool`, ...); capacity is fixed at
  `init()`, nothing grows implicitly. A full container is a Debug assert (D-38): size capacity from
  the real need, and use the `try_` variants where running out is expected.
- **New code uses the engine's primitives over raw pointers wherever that costs nothing at run
  time.** That means:
  - an `Array` rather than a pointer and a count;
  - a `HashMap` rather than a hand-written table;
  - `mem::UniquePtr` for a single owned object, and `mem::UniquePtr<T[]>` from
    `mem::make_unique<T[]>(tag, count, alignment)` for an owned buffer (a stack, DMA staging);
  - `std::span` to view memory someone else owns;
  - range-for over containers, unless the loop needs the index.

  A raw pointer stays where it is the right tool: a non-owning reference, a DMA or
  memory-mapped address, a hot path where a measured cost says so, or a C API. Keep layout-driven
  exceptions (one allocation shared by several arrays) only when the layout matters, and say why
  in a comment.
- Sized types are `u8..u64`, `s8..s64`, `f32`, `usize`, `isize` from `engine/types.hpp`. They are
  the fundamental types ps2sdk's `tamtypes.h` uses (`u32` = `unsigned int`, `u64` =
  `unsigned long long`) on every platform, so `ember::u32` *is* the SDK's `u32` and pointers pass
  to ps2sdk without casts (static_asserted in `types.hpp`). printf specifiers are the same
  everywhere: `%u`/`%d` for 32 bits, `%llu`/`%lld` for 64 bits, `%zu` for `usize`.
- **Do not use `<cstdint>` types (`std::uint32_t`, ...) in engine code.** On the EE ABI
  `std::uint32_t` is `unsigned long` (long is 32-bit), so `std::uint32_t*` does not convert to the
  SDK's `u32*` and `%u` rejects it. Code generated by oxide-vusl uses `std::uint32_t` for its
  constants: `static_cast<u32>` them at the use site. (quake2-ps2 backend-cpp)
- Use `ember::Qword` for qword transfers. It has `qword_t`'s members and layout but is
  `alignas(16)`: **ps2sdk's `qword_t` (and `u128`) is only 8-byte aligned on the EE ABI**, which
  lets `lq`/`sq` silently drop address bits. Convert at SDK calls with `to_sdk()`.

## Floating point

- **`double` is banned in engine code**: the EE does it in software, and it caused most dropped
  frames in quake2-ps2. Float literals take the `f` suffix; cast ints to `f32` explicitly;
  `-Wdouble-promotion` and `ember-lint` enforce it. No `strtod`/`strtof`/`atof` or
  `printf("%f")` in engine code (they go through `double`): use `ember::parse_f32` and
  `format_f32` (`engine/float_conv.hpp`, exact and identical on both platforms, D-41). ember-lint's
  `float-conv` rule flags the C parsers; `%f` inside a format string it cannot see.
- No NaN/Inf, truncating rounding and constexpr folding differences: see ps2-platform.md (EE FPU).
- `-fno-signed-zeros` is the flag that pays: it lets GCC emit branchless `min.s`/`max.s` for
  clamps. `sqrtf`, `fabsf` and `1/sqrtf` already compile to `sqrt.s`/`abs.s`/`rsqrt.s`; `floor`,
  `ceil`, `sin`, `cos`, `pow` stay libm calls, hence `ember::math`. Reassociation, reciprocal math
  and contraction (`-ffp-contract=off`, D-40) stay off so scalar code performs the operations the
  VU0 paths perform, in their order; it still is not bit-exact against them (VU0's and the FPU's
  multipliers round differently: math/vu0_tests.cpp). (doom3-bfg-ps2 performance, quake2-ps2
  performance)

## Memory and allocation

- Allocate only through `mem::alloc/create/make_unique` with an explicit `mem::Tag`. Plain `new`
  goes to `Tag::Untagged` and warns. Default alignment is 8; request 16/64/128 with
  `mem::Alignment`. DMA, SIF and IPU buffers are `Align64` and sized in whole 64-byte units.
- No allocation before `mem::enter_main()`. A global whose constructor allocates uses
  `DeferredObject<T>`. See memory.md.
- Fatal allocation failure is `fatal_error`; `try_alloc` and streaming-heap handles return
  failure for callers that can recover.

## Asserts, verification and logging

- `EMBER_VERIFY` runs in every build and is for load- and init-time validation (boot, subsystem
  `init`, asset/package/format/config loads, console commands). Fail gracefully (return false,
  release partial ownership) or `fatal_error` naming the cause.
- `EMBER_ASSERT`/`EMBER_ASSERT_MSG` are for per-frame and render-time preconditions (draws, GS
  packets, texture binds, fences, ownership). Debug only; Profile and Release compile them out
  (decision D-13). Assert liberally; accept UB in Release rather than slow the hot path.
- Control flow is not validation: a clipped primitive, or a bind that returns false because a
  texture is not resident, stays an ordinary branch in every build.
- The asserted condition must have no side effects and must not be the only use of a variable:
  keep a call whose result is only asserted outside the macro
  (`const bool ok = draw(...); EMBER_ASSERT(ok);`), and put assert-only variables under
  `#if EMBER_ENABLE_ASSERTS`.
- Fatal paths are `EMBER_COLD_FN` and failure branches `[[unlikely]]`. Never put `EMBER_COLD_FN` on
  per-frame code (it optimizes for size and forbids inlining). `fatal_error` is `[[noreturn]]`,
  so GCC's `-Wnull-dereference` sees it; keep that contract on any new fatal helper.
  (doom3-bfg-ps2 ps2-backend-cpp)
- Log arguments must be free of side effects: when `EMBER_ENABLE_LOG` is 0 the calls become empty
  inline functions and the arguments may not be evaluated. `ember-lint` checks it. Log format
  strings are C-style and checked via `EMBER_PRINTF_FMT`.
- Anything printed on a fatal path goes through the log sinks that survive a crash (and the
  crash screen), not a bare `printf`. See ps2-platform.md (fatal paths).

## Passing the strict `-Werror` set

Only implicit conversions warn; an explicit `static_cast` fixes most. (quake2-ps2 backend-cpp)

- `-Wcast-align`: byte buffer to struct pointer goes through `void*`:
  `static_cast<const T*>(static_cast<const void*>(p))`.
- `-Wconversion`/`-Wsign-conversion`: `int / sizeof(X)` promotes the int to `usize`; write
  `static_cast<int>(sizeof(X))`. Do size arithmetic in `usize`; a 32-bit product that can wrap to 0
  leaves vectors/buffers null and trips `-Wnull-dereference`.
- `-Wdeprecated-copy`: a user-provided `operator=` on an aggregate errors at every copy site. Wrap
  the class definition in `#pragma GCC diagnostic push/ignored/pop`; GCC checks the state at the
  class, not the use. Declaring a copy constructor instead ends aggregate init in C++20.
- `-Wclass-memaccess`: `memset` of a type with default member initializers needs
  `static_cast<void*>(&obj)`.
- `-Wsign-conversion` on a template array bound: write `T a[static_cast<u32>(N)]` and keep the
  template parameter signed so comparisons with int counters stay clean.
- `-Wduplicated-branches` trips when an enum value is 0 (`pal ? Psm::Ct32 : 0`).

## EE code generation facts

- **Count memory operations, not instructions.** ALU is the cheap half; a version with 9 more
  instructions but fewer loads/stores was faster. (doom3-bfg-ps2 performance)
- GCC **never emits `lq`/`sq`** on its own: struct copies of `alignas(16)` types, `__int128`,
  `vector_size(16)` and aligned `memcpy` lower to `ld`/`sd` pairs. Use `copy_qword`/`store_qword`
  (`engine/qword.hpp`) at memory-to-memory sites. A transparent `lq`/`sq` `operator=` on
  `Vec4`/`Mat4` was measured and rejected (+56% instructions: asm memory operands push promoted
  locals back to memory).
- `lq`/`sq` silently drop the low 4 address bits, so a misaligned qword access corrupts data
  instead of faulting; `ld`/`sd` fault if not 8-aligned. Check alignment of anything that reaches
  them (embedded blobs need `.balign 16` before **each** blob, not once per file).
  (LESSONS_LEARNED ch. 10, ch. 34)
- **64-bit integer arithmetic is partly libgcc.** The R5900 has no 64-bit multiply or divide:
  u64 `/` and `%` call `__udivdi3`/`__umoddi3`, and a u64 product of two values that are not both
  u32 calls `__muldi3` (u32 × u32 widened is one `multu`). **u64 to `f32` calls `__floatundisf`**,
  which libgcc may route through software `double`; convert the two u32 halves instead
  (`time::detail::u64_to_f32`). u32 to `f32` is inline (`cvt.s.w` plus a fix-up). Keep these off
  hot paths; a cold report may divide once.
- `__builtin_clz`/`__builtin_ctz` are libgcc calls (no count-zeros instruction beyond `plzcw`).
  Use `count_leading_zeros()` (`engine/bits.hpp`, compiles to `plzcw`) or plain compares in hot
  code.
- `-fno-strict-aliasing` makes GCC spill and reload pointers around stores. Fix it with a local
  `__restrict` copy at the use site (`T* const EMBER_RESTRICT p = tri.pos;`). `__restrict` on
  struct members changes nothing. Check the disassembly per site; it pays only under register
  pressure. Declare restrict locals after any flush call in the loop body, and copy a cursor passed
  by reference into a local (its address-taken form stays in memory).
- ps2sdk `packet2_add_*` costs about 5 memory ops per word (it reloads `packet->next` around every
  store). In hot emission take a local `Qword* EMBER_RESTRICT q = pkt->next`, write whole qwords,
  and store `next` back once.
- Hot loops spill when two channels or many live values share one body: split per channel and
  spell taps out; `-O2` leaves loops over small constant arrays rolled and reloads each element.
  (quake2-ps2 audio)
- `EMBER_COLD_FN` plus per-object `-Os` is for load-time and debug-only code. Re-measure `-O2` vs
  `-O3` at M5 (decision D-9).
- A direct `calloc`/`free` pair can be optimized away by GCC, including its `errno` effects. Call
  through a volatile function pointer when a test must observe allocation behaviour.
  (doom3-bfg-ps2 ps2-platform)
- Code with EE/VU0 inline asm cannot run on the host. Prove rewrites on target; see performance.md.
