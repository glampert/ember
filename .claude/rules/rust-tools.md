---
paths:
  - "tools/**/*.rs"
  - "tools/**/Cargo.toml"
  - "tools/**/Cargo.lock"
  - "tools/scripts/**"
---

# Rust tools (`tools/`)

Crate list, cooking flow and CLI purposes are in docs/architecture/tools.md. This file is the working
conventions.

## Workspace and lints

- One Cargo workspace at `tools/Cargo.toml` on the latest stable Rust, edition 2024, with shared
  `[workspace.lints]`. New tools are crates in `tools/crates/`; libraries hold logic, binaries
  (`ember-cook`, `ember-run`, `ember-mcp`, `ember-prof`, `ember-lint`) stay thin.
- `cargo fmt` clean and `cargo clippy --all-targets -- -D warnings` clean; CI also runs
  `cargo fmt --check` and `cargo test`. Do not add `#[allow]` to silence clippy without a comment
  saying why; fix the code.
- `unsafe_code = "forbid"` at workspace level. A crate that needs `unsafe` documents why in its
  manifest and keeps it in one small module. Prefer `bytemuck` for `#[repr(C)]` layouts.
- Errors: `anyhow` in binaries, `thiserror` in libraries. No `unwrap`/`expect` on data read from
  files, the network or a child process; return an error that names the file and the field.
- Release builds keep overflow checks; offset-plus-length arithmetic on file data is checked and
  out-of-range or misaligned sections are rejected before a typed view is exposed.
- Python is allowed only for small scripts in `tools/scripts/`; anything a test or CI depends on is Rust.
- Comments say why the code matches the hardware or format, with the probe or source that shows it;
  comment on behaviour, not history. Paths to repository data come from
  `env!("CARGO_MANIFEST_DIR")`, never absolute or machine-local paths.
- `external/oxide-vcl` is a submodule built with `cargo build --release --locked`; `ember-cook` may
  depend on its `vusl` crate by path to read program reflection JSON.

## Formats and codegen

- `ember-formats` owns the `#[repr(C)]` binary layouts, versions and magic numbers and **generates the
  C++ headers** in `engine/assets/formats/generated/` with `static_assert`s on sizes and field
  offsets. Never edit generated headers by hand. `ember-cook codegen --check` runs in CI and fails when
  they are stale.
- **Every binary format change bumps the format version** in `ember-formats`. The engine refuses a
  mismatched version with a clear error, so do not rely on "old files still parse".
- A VU program change that alters batch layout or packet shape also changes cooked data (the batch
  limits come from each program's reflection); bump the version and re-cook.
- **Alignment is part of the format.** Round every payload start up to its consumer's boundary in the
  producer (16 for qword DMA, 64 for SIF/IPU, 2048 sectors for packages), initialize the padding and
  record the padded offset in the file. The generated binary and any generated tables are one ABI: the
  consumer depends on the producer's real outputs, so a stale stamp cannot link mismatched metadata.
  Repackers must distinguish the original payload from a previously appended section so repeated runs
  do not accumulate padding.
- Encoder and engine constants that form a wire ABI (audio chunk size, ring geometry, GS CLUT order)
  are derived from one definition and covered by a test; see iop.md for the audio chunk contract.
- `ember-vif` mirrors the C++ `gfx::vif` encoders bit for bit; `ember-gs` mirrors the GS memory model
  (swizzle/unswizzle PSMCT32/16, PSMT8/4, CSM1 CLUT order, block/page math, far-corner footprint).
  Their goldens come from target or PCSX2 readback, not from the tool's own output.

## Cooking

- `ember-cook` is incremental by content hash (cache in `build/cache/`), tracks dependencies between
  assets, cooks in parallel and produces **deterministic output** (same inputs, same bytes); a no-op
  re-cook takes under a second. One cooked output serves both platforms (D-8).
- The cooker enforces and warns on content budgets (batch, vertex, texture per section; skinned
  batches <= 24 joints; unique vertices per batch from the program layouts); budget numbers live in
  docs/architecture/budgets.md, not in cooker code comments.
- Textures: quantize to PSMT8/PSMT4, store opaque CLUT alpha as `0x80`, apply the CSM1 reorder, rebase
  ST by whole repeats per face, resample non-power-of-two tiling textures. See gs-renderer.md.
- Audio: SPU2 ADPCM encoder with noise shaping and per-block filter/shift choice; loop flags per
  iop.md; encoded chunk geometry matches the IRX module.

## Tests

- Every crate has unit tests. Cooker crates also have golden-file tests against small fixtures in
  `tools/crates/<crate>/tests/data/`; a golden changes only with an explained format or algorithm
  change.
- Behaviour that needs local (untracked) data is marked with an ignore attribute that names the
  requirement and reads files at run time (never `include_str!`); every behaviour also has a test that
  runs without local data (an inline program or a small fixture).
- `ember-run` follows testing.md: it launches PCSX2 only with `-batch -elf ... -logfile ...`, or
  `-batch -fastboot -logfile ... -- image.iso` for a disc image (plus `-gameargs` for the
  program's arguments, and `--stage` files copied into the run folder), checks the user's settings read-only, never edits them,
  stops its own child with SIGINT (at the test summary, the end of a crash report or `Goodbye (exit code N)`) and
  refuses to touch other PCSX2 processes. It parses `[EMBER-TEST]` markers and `EMBER_TESTS_DONE`, rejects a run
  with a crash/TLB/bus error even if PASS was printed, and symbolizes addresses against the same
  build's ELF.
- `ember-lint` implements the banned-API list from cpp-style.md; a new banned item needs a lint test
  with a positive and a negative fixture.
- Test fixtures and test programs avoid names that collide with hardware registers or instruction
  mnemonics where the language treats them specially (VCL/VUSL: `p`, `q`, `r`, `i`, `acc`, `clip`,
  single letters `x/y/z/w`, a tag spelled like an instruction). (oxide-vcl rust)
