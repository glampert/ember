# Decision Log

Decisions taken while turning [design.md](design.md) into the architecture in
[architecture/](architecture/overview.md). Each entry is numbered and stays numbered; a
decision that is revised gets a new entry that references the old one.

| ID | Decision | Rationale |
|---|---|---|
| D-1 | Dual license, **MIT OR Apache-2.0**. Only the author's own PS2 backend code from quake2-ps2 and doom3-bfg-ps2 is ported; anything derived from id Software code is rewritten. Provenance is recorded in [reuse.md](reuse.md). | Permissive licensing for an engine meant to be reused; matches oxide-vcl. The earlier ports are GPL, but the author holds copyright on their own backend code and can relicense it. |
| D-2 | CMake for every target, with Ember's own toolchain files. Plain Makefiles for PS2 only if CMake hits a blocker in M0. | ps2sdk's sample toolchain files prove CMake works but are outdated (`CMakeForceCompiler`, no VU or IRX rules). |
| D-3 | VU programs are written in VUSL and compiled with oxide-vusl; the generated headers are the EE↔VU contract. | Measured gains over openvcl in both ports; layout mismatches become build errors. |
| D-4 | Row-major matrices, row vectors (`v' = v * M`). PC shaders use `row_major`. | Keeps the ported VU0 macro-mode assembly unchanged. |
| D-5 | The same polynomial math functions on PC and PS2. | Host and target results stay close; avoids `<cmath>` and `double`. |
| D-6 | New top-level `samples/` directory for game code; the first sample is `samples/third-person-game`. | design.md's layout has no place for game code; the sample also dogfoods the submodule workflow. |
| D-7 | Includes are written `#include "ember/engine/..."`. The include root is the directory containing the checkout. Games use Ember as a git submodule named `ember`; CMake checks the directory name, and every setting is target-scoped. | Unambiguous includes in game repos; works the same standalone and as a submodule. |
| D-8 | One cooked format per asset, native to the PS2. The PC converts on load through shared decoders. | One cook, two loaders; the decoders also serve host tests and capture comparison. |
| D-9 | Profile and Release use `-O3` as specified. Re-measure `-O2` vs `-O3` at M5 and consider per-file `-Os` for cold code. | doom3-bfg-ps2 measured `-O3` adding 0.7 MB for no gain; Ember's code may differ. |
| D-10 | Videos are cooked as MPEG-1 (IPU on PS2, pl_mpeg on PC). Fallback: MPEG-2 plus a PC-only transcode. | One stream for both platforms; the IPU's MPEG-1 mode is verified in M9. |
| D-11 | `design.md` moved to `docs/design.md`. All files under `docs/` use lower-case names. | Requested; the docs tree is consistent. |
| D-12 | No virtuals or concepts for platform parity: each platform uses the same class and member names, and a missing member is a compile error at the call site. Virtuals are fine where dispatch is rare (e.g. `world::System`, one call per system per tick). | Zero-cost dispatch, no dependency on concepts. |
| D-13 | Profile builds have no asserts. ASan/UBSan builds use `-O1`. | Profile performance stays close to Release; sanitizer builds stay fast enough for smoketests. |
| D-14 | The default allocation alignment is 8; over-alignment (16/64/128) is requested explicitly with `enum class Alignment`. | Matches the EE's default new alignment; an enum class blocks implicit integer conversions. |
| D-15 | Package entries are optionally miniz-compressed and inflated on the EE. Textures keep a resident low-mip fallback; missing models draw nothing. | Less bandwidth on slow devices; classic texture streaming fallback. |
| D-16 | The USB keyboard is opt-in and costs nothing when unused. The pad is auto-detected on port 0 or 1. | The keyboard poll stalled frames in earlier ports; most games never need it. |
| D-17 | EE-side IOP code lives in `engine/ps2/sys/iop/`; IRX module sources live in `engine/ps2/iop_modules/`. | Keeps the EE-side manager apart from the code that runs on the IOP. |
| D-18 | A local git repo from the first phase. The vertical slice comes in two stages: v1 with a resident level and sound effects, v2 with a multi-section streamed level. | Gets a playable slice early, then proves streaming on the same game. |
| D-19 | Systems (`world::System`) are a virtual interface and may hold state. | One virtual call per system per frame is negligible, and stateful systems are simpler. |
| D-20 | `ember::u8..u64`/`s8..s64` are the fundamental types `tamtypes.h` uses (`u32` = `unsigned int`, `u64` = `unsigned long long`) on every platform. Engine code does not use `<cstdint>` types. | Found in M0: on the EE ABI `std::uint32_t` is `unsigned long`, so its pointers don't convert to the SDK's `u32*` and `%u` rejects it. Matching the SDK also gives the same printf specifiers on every platform. |
| D-21 | `ember::Qword` is an `alignas(16)` union with `qword_t`'s members and layout, not an alias of it; `to_sdk()` converts at SDK calls. | Found in M0: `qword_t` (and `u128`) is only 8-byte aligned on the EE ABI, and `lq`/`sq` silently ignore the low address bits. |
| D-22 | Until M1's heap exists, `.bootdata` (embedded IRX modules) sits with the read-only data below `_end`. M1 moves it past `_end`, into the heap arena, as in doom3-bfg-ps2. | Without Ember's heap, newlib's heap starts at `_end` and would overwrite boot data placed after it. |
| D-23 | The PS2 toolchain file uses `gcc-ar`/`gcc-ranlib`. | Plain `ar` writes no symbol index for `-flto` objects, so LTO links of `libember_engine.a` failed. |
| D-24 | The IOP toolchain file (`ps2-iop.cmake`) is written with the first IRX in M7, not in M0. | Nothing builds for the IOP before `ember_audio`; an untested toolchain file would rot. |
| D-25 | C++ headers use the `.hpp` extension. `.h` is kept for headers that C code also includes (the EE↔IOP protocol headers, compiled by the C IOP toolchain) and for third-party/SDK headers; generated C++ headers are `.hpp` too (`<name>.vusl.hpp`). | Tells C++-only headers apart from C-compatible ones at a glance, which matters once IOP modules (C) share headers with the EE. |
| D-26 | Games implement `ember::game::Game` (virtual `config`/`init`/`update`/`render`/`shutdown`) and write `EMBER_IMPL_GAME_MAIN(Type)`; the engine owns `main()`, platform setup, the loop and pacing ([game.md](architecture/game.md)). | Samples and games carry no platform code and build unchanged for PS2 and PC. One virtual call per hook per frame is negligible (as D-19). |
| D-27 | `Color` alpha is stored in the platform's native scale (`kColorAlphaOpaque` = 0x80 on PS2, 0xFF on PC), built through constexpr `Color::opaque`/`Color::translucent`. | No per-vertex alpha conversion in the backends; a raw alpha byte is the one thing that differs, and the factories hide it. |
| D-28 | A minimal Vulkan backend (volk, swapchain, one pipeline), `glslc` shaders (`ember_add_shaders`) and the first slice of the renderer API (`Renderer`, `Canvas::triangles`, clear colour) are pulled forward from M3 for the game framework. Vulkan 1.2 + `VK_KHR_dynamic_rendering`, as rendering.md §1.8. | Proves the renderer API on two backends from the start; PC shows the same picture as PS2. |
| D-29 | VU1 programs live in `vu1progs/` folders (`engine/ps2/renderer/vu1progs/`, later `engine/ps2/gfx/vu1progs/`), the doom3-bfg-ps2/quake2-ps2 convention. Replaces `gfx/vu/programs/` in the earlier docs. | One convention across the ports and Ember. |
| D-30 | hello-triangle no longer starts `libsd.irx`; IRX embedding (`ember_embed_irx`) stays and is next exercised by M2's module manager. | Starting a module is IOP boot work, which belongs to the engine (M2), not to a sample. |
| D-31 | A platform class whose state can stay private (`sys::Window`, `renderer::Backend`) may have one shared declaration with a definition per platform `.cpp`, its state in that `.cpp`. Same names on every platform, as D-12. | Keeps ps2sdk and Vulkan headers out of game code, without virtuals or a dispatch header per class. |

## Risks

| Risk | Mitigation |
|---|---|
| A 60 fps target with real 3D content (doom3-bfg-ps2 targets 30 fps). | Content budgets enforced by the cooker; frame-log gates on hardware from M3 onward. |
| Beam racing is fragile: a late strip corrupts the picture, and replay multiplies VU1/GS cost. doom3-bfg-ps2 rejected it for world rendering. | Opt-in mode with its own content budget and a 480p watchdog; scheduled late (M10). |
| Defragmenting with DMA references in flight. | Fenced moves (`last_used_frame < completed_frame`), pinning, relocation callbacks, heavy stress tests. |
| Complexity of a custom IRX; one drive shared between EE and IOP reads. | Small, well-tested IOP module; deep stream buffers; an IOP-side read scheduler; soak tests. |
| PCSX2 fidelity gaps (EE cache, GS/VU timing, VU overruns, ST precision). | Hardware runs are required for gates. |
| ps2sdk quirks (sysconf, macro bugs, `mcInit` hang, fileXio close return value). | Rules files plus wrappers that never use the buggy APIs. |
| ImGui uses `double` for time, which is soft-float on the EE. | Debug/Profile only; never in Release. |

## Open questions

- Exact hi-res VRAM layout for 1080i (field-height buffer vs. alternatives). Decided in M10.
- Whether VU0 micro-mode particles beat VU1-only particles. An experiment in M8.
- Default PAL profile (32/32 leaves only 917,504 B for textures). Decided with captures at M5.
| D-32 | `StringId` keeps names only in Debug, in a fixed static table filled by `register_string_id()`; two names with the same hash are a `fatal_error`. Profile and Release store hashes only. | Names are a debugging aid; checking collisions where names exist catches them before they ship, at no cost to the other builds. Fixed storage because the name table predates the heap. |
| D-33 | The PC heap runs the same `mem::Allocator` as the PS2 over one arena reserved by `enter_main()`, except ASan builds (`EMBER_ENABLE_ASAN`), which allocate each block from the system behind a poisoned header and 16-byte guard. | Ledgers and allocator behaviour match the console on the host; ASan can only check what the system allocates, so the sanitizer build trades the shared code path for per-allocation overrun, underrun, use-after-free and leak detection. |
| D-34 | Global `operator new`/`delete` and every C library allocation entry point (newlib's reentrant `_r` variants included) are replaced on PS2 only, all into the one heap. PC leaves the process allocator alone. Raw `new`/`delete`/`malloc`/`free` in `engine/` and `samples/` are an `ember-lint` error outside the mem module. | On the EE every byte must come from the arena and newlib's own malloc must never link; on PC third-party libraries (glfw, MoltenVK, the Vulkan loader) allocate through the process allocator and must not count against Ember's arena. The lint keeps engine code tagged on both platforms. |
| D-35 | `.bootdata` moves past `_end` into its own segment at the first page past it; the heap holds it as its arena's first block until `release_boot_data()`. Its first 64 bytes (`.bootdata.header`, emitted by `ember_embed_irx`) are spare for that block's header. Closes D-22. | The embedded IOP modules cost no RAM once started, as in doom3-bfg-ps2; crt0 clears `.bss` only up to `_end`, so the loader's copy survives until the heap takes it. |
| D-36 | `EMBER_MEM_ARENA_MB` is a numeric build setting (CMake cache variable, always defined, 32 to 255; default 32 on PS2, 128 on PC), the one exception to the 0/1 rule for `EMBER_*` macros. | A special build (an emulated 128 MB devkit, a measurement build with PCSX2 `ExtraMemory`) changes the arena without code changes; `-Wundef` still catches a missing definition. |
| D-37 | `sys::current_thread_id()` (`engine/sys/thread.hpp`) exists ahead of M2's threading module. | The heap's owner-thread check works on both platforms from the start; M2's `Thread` and friends join it in the same module. |
| D-38 | Inserting into a full container (`Array`, `FixedArray`, `RingBuffer`, `HashMap`, `Pool`) is an `EMBER_ASSERT`: checked in Debug, unchecked in Profile/Release. `try_` variants return false, nullptr or `kInvalidHandle` for callers that can recover. | Containers sit on per-frame paths, and capacity is sized at `init()` from the real need; a capacity bug shows in Debug like any other per-frame precondition (D-13). |
| D-39 | `perspective()` maps depth per platform with larger depth meaning closer on both: z/w from +1 (near) to −1 (far) on the PS2, reversed-Z [1, 0] on PC. NDC +y points down on both. The GS guard band (±width/4096) is a renderer frame constant, not part of the projection. | The PS2 range is what VCLIP's \|w\| tests and the GS's GREATER_EQUAL depth test expect; reversed-Z is Vulkan's best precision. With the guard band in the renderer, `perspective()` needs no screen size and frustum extraction stays exact. |
| D-40 | Every build compiles with `-ffp-contract=off`. | The EE never fuses `a*b + c`; Clang fuses it on arm64 by default. Without fusion a PC rounds the same operations as the EE, so the remaining difference is the rounding mode, and arm64 and x86 PCs agree with each other. |
