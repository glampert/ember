---
name: vu-program
description: Write or change a VU1 microprogram in VUSL (oxide-vusl), wire it into the CMake build and the EE code through its generated header. Use when working on .vusl/.vush files or VU1 rendering code.
---

# VU1 programs (VUSL)

Read `.claude/rules/vu-microprograms.md` first. Language reference: `external/oxide-vcl/docs/VUSL.md`.

1. **Source.** Engine programs live in `vu1progs/` folders (the doom3/quake2 convention, D-29),
   e.g. `engine/ps2/renderer/vu1progs/<name>.vusl` (shared layouts in `*.vush`). A game's own
   programs live in a `vu1progs/` folder of the game.
2. **Build.** Add the program with `ember_add_vu_programs(<target> SOURCES ... DEPENDS <shared
   .vush>)`, or `VU_PROGRAMS`/`VU_DEPENDS` in `ember_add_game_executable`. The build runs
   `oxide-vusl --warnings-as-errors --header=<bin>/vu/<name>.vusl.hpp -o<bin>/vu/<name>.vsm`, then
   `dvp-as`. oxide-vusl is built from `external/oxide-vcl` by cargo on first use.
3. **Contract.** Include the generated header as `"vu/<name>.vusl.hpp"` after defining
   `VUSL_DECLARE_PROGRAM` (see `engine/ps2/renderer/backend.cpp`). Use its structs,
   `k...Address` constants and batch limits; `static_assert` EE-side structs against it so a
   layout change fails the build. Its constants are `std::uint32_t` (`unsigned long` on the EE):
   cast to `u32` for logging/arithmetic.
4. **Size batches by their last write**: an overrun into the other half of the double buffer
   hangs a real console while PCSX2 shows nothing.
5. **Verify** on target: a program that builds can still be wrong. Use the engine log, and VRAM
   captures / VU memory dumps once available; hardware for anything timing or overrun related.
6. Inspect the generated `.vsm` in `build/<preset>/.../vu/` when tuning; oxide-vcl's cycle model
   (`--reflect`, the vusl crate's tests) estimates cost because PCSX2 shows none.
