# Rust Tooling (`tools/`)

Host tools are written in Rust: a single Cargo workspace on the latest stable Rust, formatted
with rustfmt, and lint-clean under `cargo clippy --all-targets -- -D warnings`. Python is
allowed for small scripts in `tools/scripts/`. See [overview.md](overview.md).

## 1. Workspace

```
tools/
├── Cargo.toml                 # [workspace], shared lints, edition 2024
├── crates/
│   ├── ember-formats/         # binary layouts + C++ header codegen
│   ├── ember-formats-derive/  # CppLayout / CppEnum derives for ember-formats (proc-macro)
│   ├── ember-gs/              # GS memory model
│   ├── ember-vif/             # VIF packet builder/decoder
│   ├── ember-tex/             # textures
│   ├── ember-mesh/            # meshes, skins, animations
│   ├── ember-world/           # levels, sections, collision
│   ├── ember-audio/           # ADPCM encoding
│   ├── ember-video/           # movie cooking
│   ├── ember-pack/            # packages, disc layout
│   ├── ember-cook/            # CLI driver (binary)
│   ├── ember-run/             # run + test harness (binary)
│   ├── ember-mcp/             # MCP server (binary)
│   ├── ember-prof/            # frame log analysis (binary)
│   ├── ember-font/            # bitmap font baker, run by the build (binary)
│   └── ember-lint/            # C++ banned-API checks (binary)
└── scripts/
```

| Crate | Purpose |
|---|---|
| `ember-formats` | The cooked formats' `#[repr(C)]` layouts (D-67), each deriving bytemuck's `NoUninit` (written with `bytes_of`: no padding) and `CheckedBitPattern` (read with `checked::try_from_bytes`: an enum out of range is an error), plus `CppLayout` or `CppEnum`. One Rust module (`common`, `package`, ...) is one header in `engine/assets/formats/generated/` (checked in): the structs and enums, `static_assert`s on every size, alignment and field offset, the module's constants, and each format's `k<Name>Magic`, `k<Name>Version` and `k<Name>LayoutHash` (FNV-1a 32 of the layouts it uses, comments left out). A version guard test pins each format's version and hash: a layout change without a version bump fails `cargo test`. Also FNV-1a 32/64 and `asset_id` (path rules in streaming.md §1). Array fields take `Pod` elements only (bytemuck); `tests/data/fixture.hpp` is the generator's golden (`EMBER_BLESS=1`), compiled into the engine's unit tests |
| `ember-formats-derive` | The proc-macro behind `#[derive(CppLayout)]` (a `#[repr(C)]`/`#[repr(transparent)]` struct with named fields; `#[cpp(format = "...", magic = "....", version = N)]` on a format's header) and `#[derive(CppEnum)]` (a fieldless `#[repr(u8\|u16\|u32)]` enum). Sizes and offsets come from `size_of`/`offset_of!`, never from the macro |
| `ember-gs` | GS memory model (D-69; port of doom3-bfg-ps2's `gs_memory.cpp` and GSTX v2's layout): PSMCT32/16 and PSMT8/4 block and unit addressing, `GsMemory` (a run of blocks written and read as the GS addresses them), buffer widths, footprints, `mip_layout` (each level placed first-fit in one run: a small level fills blocks a larger one leaves), `rectangles` (the 64-wide PSMCT32 rectangles that write a run at any block), CSM1. Its C++ twin is `engine/assets/decode/gs_swizzle`; the two share test vectors, and `GsSwizzle.MatchesTheGs` (PCSX2) compares the C++ one with images the GS stored and read back |
| `ember-vif` | VIF packet builder and decoder, mirroring `gfx::vif` encoders bit for bit |
| `ember-tex` | Ember's image baker (D-64), a library and a binary on the `image` crate (JPEG, PNG, TGA). Built so far: `ember-tex splash` (D-56) fits an image into 512×192 by area averaging on premultiplied alpha, picks 256 colours by median cut, maps the picture onto them with Floyd-Steinberg and writes the indices and a CSM1-ordered PSMCT32 CLUT (alpha 0x80) as `<stem>.splash.{cpp,hpp}` (`cmake/EmberSplash.cmake`); `ember-tex material` (R4) resizes a colour map and a NormalGL map to a power of two (512) by area averaging, quantizes the colours to 256 by median cut refined by k-means with no dither (texture-space dither does not survive bilinear magnification), clusters the normals into 256 by spherical k-means (seeded by median cut, the largest dot product, renormalized centres), and writes a `renderer::MaterialImage` as `<stem>.material.{cpp,hpp}` (`ember_add_material`, `cmake/EmberTex.cmake`); `ember-tex displacement` (R6, D-66) resizes a height map to SIZE by area averaging, fades it to 0 at the borders, box-filters it at each of four levels' point spacings (1, 2, 4 and 8 quads a patch side, 8 x 8 patches) with central-difference gradients per level, writes the points patch by patch as V4_16 (each patch whole qwords), and clusters the relief the finest level leaves out (the map minus its bilinear surface) into 256 normals by spherical k-means, as `<stem>.displacement.{cpp,hpp}` holding a `renderer::DisplacementImage` (`ember_add_displacement`); `--preview`/`--preview-dir` write the quantized pictures. Deterministic; golden-tested on fixtures in `tests/data/`. To come in M4: palettization to 4/8-bit by quality, mips, CLUT packing, `.etex` cooking, fallback-mip entries |
| `ember-mesh` | glTF 2.0 import. Splits meshes into batches that fit VU1 memory (≤ 88 unique vertices at 3 qwords per vertex), builds strip index streams, quantizes (s16 positions, 4.12 UVs), partitions skins (≤ 24 joints per batch), samples and compresses animations. Writes `.emdl`/`.eanm` |
| `ember-world` | glTF scene → sections, portals, static batches, lightmap layers, entity spawns from node `extras`, collision BVH. Writes `.ewld`/`.ecol` |
| `ember-audio` | WAV/FLAC decode, resampling, SPU2 ADPCM encoder (port of quake2-ps2's `musenc`), loop points, `.esnd` banks and `.estr` streams |
| `ember-video` | drives an external ffmpeg to produce MPEG-1 elementary streams, interleaves `.emv` with ADPCM audio |
| `ember-pack` | `.epk` packages (D-68): `PackageBuilder` lays entries out in the order added (the access order), each from a 2048-B sector, with the TOC sorted by id and zero padding; `prepare`/`CompressionPolicy` decide each entry's storage (raw deflate at a fixed level; `Auto` keeps it when it saves a sector and an eighth); `read_package` checks a package as the engine's `assets::Package` does, for tests and `ember-cook list`. Golden: `tests/data/fixture.epk`. To come: ISO image mastering (M11) |
| `ember-cook` | The cooker (a library and a thin binary). `ember-cook cook <manifest.json> --out <x.epk> [--cache <dir>] [--depfile <file>]` (D-68): a JSON manifest (`root`, then `assets` in access order, each `path`, `type` `json`\|`blob` and `compress` `auto`\|`never`\|`always`) cooked in parallel into a package; JSON is validated (serde_json) and stored as text. The cache holds each asset as stored, keyed by FNV-1a 64 of the cooker's version, type, options and input bytes; the package is rewritten only when its bytes change (else only touched); the depfile names the manifest and every input. `cmake/EmberCook.cmake`'s `ember_add_package(<target> MANIFEST <file> [NAME <n>])` runs it into `<bin>/packages/<target>/<n>.epk` with the cache in `<build>/cache/cook/`, so a no-op build cooks nothing. `ember-cook list <x.epk> [--manifest <m>]` prints the TOC (with paths from the manifest). `ember-cook codegen [--check] [--out <dir>]`: writes the generated headers (untouched files keep their timestamps), or fails naming each stale or extra one and its first differing line; `tools.yml` runs `--check`, and `cargo test` checks the same. To come: dependencies between assets (A3's materials name textures) |
| `ember-run` | launches PC builds, PCSX2 (`-batch -elf`, HostFs; program arguments via `-gameargs`; stops at the summary, the end of a crash report (`crash report end`, or 3 s after the last FATAL line) or `Goodbye (exit code N)`) or a console via ps2client. Collects logs and captures, parses `[EMBER-TEST]` markers, copies `--stage` files into a PCSX2 run's folder (a recording from an earlier run), a game's smoketest references (`<bin>/references/<stem>/`, D-65) and its packages (`<bin>/packages/<stem>/*.epk`, D-68) as well; `--bless <dir>` runs a game's `--smoketest --bless` (a PC run in its own run folder, through `--user-root`) and copies the references it wrote into `<dir>` (the game compares, ember-run stages and blesses), symbolizes a crash report's `#N 0x...` frames against the ELF that ran (one batched `addr2line -f -C -i`, printed and written to `crash.txt`; core.md §2). Replaces doom3-bfg-ps2's `run_pcsx2_test.py` |
| `ember-mcp` | MCP server for coding agents ([debug-and-testing.md §2](debug-and-testing.md#2-debug-link-and-mcp)) |
| `ember-prof` | frame log analysis (`.eflg`, written with `--frame-log`; core.md §7.3). Today: `summary <file> [--budget-us 16683]` (frame time and each marker path's mean, p95 and max, counters, frames over budget with their costliest chain, notes, `Lost` bytes, whether the End record is there) and `csv <file>` (one row a frame, a column per marker path and counter). A truncated tail is reported, not refused. Later: comparisons between runs, VU cost fits |
| `ember-font` | bakes a monospace bitmap font (BDF, or Unifont `.hex`) into C++ (D-62): the printable ASCII glyphs in an `Indexed8` atlas (as many glyphs a row, up to 16, as make the smallest power-of-two atlas at least 128 wide), cells sized from the ASCII glyphs' extents, an optional one-pixel shadow (`--shadow`, palette index 2), a linear palette (0 transparent, 1 white, 2 black, alpha 0x80) and the metrics as a `renderer::FontImage` in `<stem>.font.{cpp,hpp}`. Deterministic. `cmake/EmberFont.cmake` (`ember_add_font`) builds and runs it; `--preview out.png` writes the atlas |
| `ember-lint` | checks engine C++ for banned headers, `double` literals, untagged `new`, side effects in log arguments, and `#ifdef` on `EMBER_*` macros |

## 2. Cooking flow

```
assets/ (glTF, PNG, WAV, MP4)                       build/cooked/<platform-neutral>/
      │                                                       ▲
      ▼                                                       │
 ember-cook ── reads asset manifest (JSON) ── content hash ── cache hit? ──yes──┘
      │ no
      ├─ ember-tex   → .etex (+ fallback mips)
      ├─ ember-mesh  → .emdl, .eanm
      ├─ ember-world → .ewld, .ecol
      ├─ ember-audio → .esnd, .estr
      ├─ ember-video → .emv
      └─ ember-pack  → .epk per level/section (+ ISO for disc builds)
```

There is one cooked output for both platforms. The PC converts on load
([streaming.md §4](streaming.md#4-pc-load-time-conversion)).

## 3. VU programs

VU programs are compiled by CMake custom commands calling `oxide-vusl`, built from the
`external/oxide-vcl` submodule ([build.md §3](build.md#3-custom-build-steps)). `ember-cook` may
depend on oxide-vcl's `vusl` crate by path, to read program reflection JSON (VU memory layout)
when it cooks batches whose sizes must match a program's buffers.

## 4. Conventions

- Standard Rust naming. `unsafe_code = "forbid"` at workspace level, except where a crate
  documents why it needs `unsafe`.
- Errors use `anyhow` in binaries and `thiserror` in libraries.
- Every crate has unit tests. Cooker crates also have golden-file tests against small fixtures
  in `tools/crates/<crate>/tests/data/`.
- Every binary format change bumps the format version in `ember-formats`. The engine refuses to
  load a mismatched version, with a clear error.
