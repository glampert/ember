# Assets and Streaming (`ember::assets`)

The asset layer sits on top of `sys::fs`. It loads and streams game assets on demand,
understands the cooked file formats, and on PC converts them at load time. Cooking is done by
the Rust tools ([tools.md](tools.md)). See [overview.md](overview.md) for the layering.

## 1. Cooked formats

Each asset has one cooked format, native to the PS2. The PS2 uses the data as it is; the PC
converts it on load with shared decoders (decision D-8).

| Ext | Content | PS2 load | PC load-time conversion |
|---|---|---|---|
| `.epk` | package: header + sorted TOC + 2048-B aligned entries in access order; each entry optionally miniz-deflated | inflate on the EE at load (quake2-ps2 `.pkz` style) | same |
| `.etex` | GS memory image (doom3-bfg-ps2 GSTX v2 lineage, D-69): every mip level placed first-fit in one run of blocks, carried by PSMCT32 rectangles; the CLUT as 256 PSMCT32 words in CSM1 order; Indexed8/4 (PSMT8/4), Rgba32, Rgba5551 (PSMCT16) | rectangles REF'd at DBP = placement + their block; TBP0 and MIPTBP1/2 relocated by one add; the CLUT copied into a palette slot | rectangles → memory image → each level unswizzled (`gs_swizzle`) to R8 or RGBA8 mips; CLUT un-CSM1'd |
| `.emat` | bump material (D-71): an Indexed8 colour map `.etex` with its CLUT, an Indexed8 normal-index map `.etex` without one (kTextureNoPalette), 256 normals as f32 bits | maps as `.etex`; normals in place | same |
| `.edis` | displacement map (D-71): four levels of V4_16 points (16-byte aligned), the relief's normals, its normal-index map `.etex` | points REF'd in place by Displace | same |
| `.emdl` | VIF-packed batches (s16 positions, 4.12 UVs, RGBA8 or normals), batch headers, bounds, materials, skin partitions | REF'd as is | VIF decode → vertex/index buffers |
| `.eanm` | quantized animation tracks | as is | as is |
| `.ewld` | world sections, portals, batches per section, lightmap pages, entity spawns | as is | as is |
| `.ecol` | quantized BVH over collision triangles | as is | as is |
| `.esnd` | SPU2 ADPCM sound bank (loop flags, per-sound headers) | IOP → SPU2 RAM | decode to PCM |
| `.estr` | interleaved ADPCM stream (music, dialog) | streamed by the IOP | streamed decode |
| `.emv` | MPEG-1 video elementary stream + ADPCM audio, 2048-B interleave | IPU | pl_mpeg |
| `.json` | configs, manifests | parsed | parsed |

```cpp
namespace ember::assets {   // engine/assets/formats/generated/common.hpp (generated, D-67)
struct FileHeader { u32 magic; u16 version; u16 flags; u32 payload_bytes; u32 payload_hash; };  // 16 B
struct AssetId { u64 value; };
enum class AssetType : u8 { Texture, Model, Animation, World, Collision, SoundBank, Stream, Video,
                            Font, Json, Blob, Material, Displacement };
}
namespace ember::assets {   // engine/assets/asset_id.hpp, engine/assets/file_header.hpp
constexpr AssetId asset_id(std::string_view path);                 // kNoAsset for an invalid path
HeaderCheck check_header(std::span<const u8> file, u32 magic, u16 version, bool verify_hash,
                         FileHeader& out);                          // Ok, TooSmall, Misaligned, ...
}
```

**Headers and versions.** Every cooked file starts with a `FileHeader`: the format's magic
(`make_4cc`), its version, flags, and the size and FNV-1a 32 hash of the payload that follows.
A loader runs `check_header` first. The engine loads only the version it was built with; a file of
another version is re-cooked, never read in a compatibility mode. Size, alignment (8: the layouts
hold `u64` fields), magic and version are checked in every build; the payload hash is a byte loop,
so loaders verify it in Debug builds only (`kVerifyPayloadHashes`), and host tests always.

**Asset IDs.** An `AssetId` is FNV-1a 64 of the asset's path relative to the asset root, with `\`
read as `/` and ASCII letters lowercased (one content tree, one set of IDs on macOS and Linux). A
path that could name its asset two ways (empty, absolute, a drive or device, an empty, `.` or `..`
component, a trailing `/`) is refused by the cooker and gives `kNoAsset` in the engine. `asset_id`
is `constexpr`, so games name assets by path at compile time; at run time it costs a libgcc 64-bit
multiply a byte on the EE.

The generated types live in `ember::assets` itself, not in a namespace for the `formats/generated/`
folder: they are the module's vocabulary (`assets::AssetId` across the engine).

**Textures.** The GSTX v2 approach from doom3-bfg-ps2: each file is the texture's exact GS
memory footprint (all mips and the CLUT) as at most seven `PSMCT32` rectangles. Uploads are
BITBLTBUF, then a REF of the cooked GIF stream under DIRECT, then TEXFLUSH; the EE never
touches a texel. Registers are cooked relative to block 0 and relocated with one add:

```cpp
tex0    = cooked.tex0    + base * (1ull | 1ull << 37);              // TBP0 and CBP
miptbp1 = cooked.miptbp1 + base * (1ull | 1ull << 20 | 1ull << 40);
```

**Format definitions.** Binary layouts are defined once in Rust (`ember-formats`) and
generated into `engine/assets/formats/generated/*.hpp` with `static_assert`s on size and offsets.
The generated headers are checked in so IDEs see them, and CI fails if they are out of date.
Byte order is little-endian everywhere.

## 2. Packages and the asset manager

Built in M4 A2 (D-68): `engine/assets/package.hpp`, `read_plan.hpp`, `asset_manager.hpp`.
`game::run` owns one manager, opted into with `game::Config::assets` and reached through
`Game::assets()` (game.md); it reads through the engine's `AsyncReader` (system.md §3.3).

```cpp
namespace ember::assets {
enum class State : u8 { Unloaded, Queued, Loading, Inflating, Converting, Resident, Failed };
enum class Mode : u8 { Streaming, BlockingAtFence };    // BlockingAtFence: deterministic smoketests

// engine/assets/formats/generated/package.hpp (D-67). Entries are 24 B, 8-aligned, sorted by id.
struct PackageHeader { FileHeader file; u32 entry_count; u32 toc_offset; u32 data_sector; u32 reserved; };
struct PackageEntry { AssetId id; u32 offset_sectors; u32 stored_bytes; u32 bytes;
                      AssetType asset_type; Compression compression; u16 reserved; };

class Package {           // .epk: header, TOC sorted by AssetId (binary search), entries in access order
public:
    bool open(const char* path, sys::fs::AsyncReader& reader);   // header and TOC read and checked
    const PackageEntry* find(AssetId id) const;
};

struct Config { bool enabled; u32 max_packages, max_assets, max_reads, inflate_budget_us; };
template <typename T> struct Asset { AssetHandle handle; };       // one reference

class AssetManager {
public:
    bool init(const Config& config, sys::fs::AsyncReader& reader);
    bool mount(const char* package_path);         // a later mount wins for an id both hold
    bool unmount(const char* package_path);       // refused while its assets are referenced
    void register_loader(AssetType type, const LoaderTable& table);
    template <typename T> Asset<T> request(AssetId id, sys::fs::Priority priority);  // refcounted
    template <typename T> const T* get(Asset<T> asset) const;     // nullptr until Resident
    template <typename T> void release(Asset<T>& asset);           // the last one frees it
    template <typename T, usize Extent> void release(std::span<Asset<T>, Extent> assets);  // each; plain arrays too
    State state(AssetId id) const;
    void set_mode(Mode mode);
    void update();       // reads landed, inflate under the budget, loaders, new (gathered) reads
    void wait_all();     // finish every request: a loading screen
};

struct LoadContext { AssetId id; AssetType type; std::span<const u8> file, payload;
                     void* user; AssetManager* manager; };   // request/release dependencies
struct UnloadContext { void* user; AssetManager* manager; };
struct LoaderTable {                     // one per AssetType; no RTTI
    u32 magic; u16 version; mem::Tag tag;  // the cooked file's FileHeader is checked against them
    void* (*load)(const LoadContext& context);
    void (*unload)(void* asset, const UnloadContext& context);
    void* user;                            // what the loader builds with (the renderer)
    // M9: void (*relocate)(void* asset, isize delta), when the streaming heap compacts.
};
struct BlobAsset { std::span<const u8> bytes; };                 // built in, AssetType::Blob
struct JsonAsset { mem::LinearArena arena; json::Document document; };   // AssetType::Json
}
```

- **Requests** of one id share a record and count references. An id no mounted package holds, an
  entry of another type than asked, or a type with no loader gives an invalid `Asset` (logged).
  A failed read, header check or loader leaves the record `Failed` until released.
- **Reads.** Each update plans the queued entries (`plan_reads`): per package, by offset,
  neighbours join one `submit_gather` while the span stays within 128 KiB and each gap within
  16 KiB (16 pieces at most); a lone entry is a plain read into an `Align64` buffer. A group takes
  its most urgent priority. Reads in flight are at most `Config::max_reads`.
- **Buffers.** Each entry's cooked file (`Align64`, whole 64-byte units, the loader's tag) lives as
  long as the asset: a loader's object may point into it, as PS2 data is used in place. A record
  released while its read is in flight is freed when the read lands.
- **Dependencies.** A loader may request assets from `load` (it gets the manager) and release
  them in `unload`: a texture keeps its fallback so. The pools never move, so a request or a
  release from inside a loader leaves the manager's records where they are.
- **M4 keeps what is requested resident.** Budgets per type, eviction, the frame fence on frees
  (`chain_done`) and the streaming heap come with M9; textures free through
  `Renderer::destroy_texture`, which waits for the chains that REF them.

**The renderer's assets** (M4 A3, D-69, D-71; `engine/renderer/render_assets.hpp`, registered
by `game::run` with `renderer::register_asset_loaders`):

```cpp
namespace ember::renderer {
struct TextureAsset { TextureId texture; PaletteId palette; TextureFormat format; u16 width, height;
                      u8 levels; assets::Asset<TextureAsset> fallback; assets::TextureFile file; };
struct MaterialAsset { u16 width, height; TextureId color; PaletteId color_palette; TextureId normal;
                       std::span<const Vec3> normals; assets::MaterialFile file; };
struct DisplacementAsset { DisplacementImage image; TextureId relief; assets::DisplacementFile file; };
}
```

- Each loader checks its file in full first (`assets::parse_texture_file`,
  `parse_material_file`, `parse_displacement_file`: every offset, size, alignment and level
  against the others, an embedded map as a cooked file of its own), so the renderer uploads and
  samples without checking again. Textures upload through `Renderer::create_cooked_texture` and
  `create_cooked_palette` (rendering.md §1.5).
- What an asset points at (normals, points, the cooked images) lies in its cooked file. Index
  maps whose palette the game lights every frame (a material's normals, a displacement's relief)
  carry no CLUT (`kTextureNoPalette`).
- `assets::decode_texture_level` decodes a cooked level to linear texels (tests, material-test's
  check, the PC's upload).

**Package layout.**
- Sector 0 holds the `PackageHeader` (magic `EPKG`) and the TOC; the header's `FileHeader` covers
  what follows it, as every cooked file's does: the rest of the header and the TOC
  (`payload_bytes` is `16 + entry_count * 24`). Each entry is a cooked file with its own header.
- Entries are 2048-byte aligned (disc sector size) and written in expected access order, so a
  section loads as a few long sequential reads.
- A texture's resident fallback mips (§3) are stored next to the section that first uses it.

**Compression.** Each entry is stored raw or miniz-deflated (raw deflate, a fixed level); the
cooker chooses per asset: `auto` (the default) keeps the deflated bytes when they save at least a
sector and an eighth of the entry, `never` and `always` override it.
- Compression pays off when it saves enough bandwidth on slow devices (USB, disc) to outweigh
  the EE inflate time.
- Data that is REF'd in place (cooked VIF batches, texture images) usually stays raw unless the
  saving is large.
- Inflate runs on the main thread in 32 KiB steps with restart points, as in quake2-ps2's
  `pkz_pack`. It works under a per-frame time budget (`Config::inflate_budget_us`, ignored in
  BlockingAtFence and `wait_all`) and writes straight into the entry's buffer (the streaming
  heap's block from M9).

## 3. Streaming model

```
            request(id, priority)
game ─────────────────────────────▶ AssetManager ── budgets, LRU, section distance
                                         │  gather adjacent entries (≤128 KiB, ≤16 KiB gaps)
                                         ▼
                                 sys::fs::AsyncReader (loader thread, 32 KiB chunks)
                                         │  SIF DMA into pinned StreamingHeap block
                                         ▼
                           inflate (budgeted) → loader → Resident
                                         │
                       renderer / audio / physics use it; mark_used(frame)
                                         │
               evict when over budget, freed after gfx::dma::chain_done(last_used_frame)
```

- **Where assets live.** Every resident asset is in `mem::StreamingHeap`
  ([core.md §3.2](core.md#32-streaming-heap)). GS VRAM is only a staging area, managed by
  `gfx::vram::TextureCache`.
- **Budgets.** Each asset type has a budget. Eviction is LRU weighted by section distance:
  sections being drawn get High priority, portal neighbours Low priority.
- **Gathered reads.** Adjacent entries are read together, up to 128 KiB with gaps of at most
  16 KiB. Hardware is latency-bound: about 33 ms per read on USB and 12 ms on HDD, measured in
  doom3-bfg-ps2.
- **Texture fallback.** Each texture larger than 32×32 has its levels from 32×32 down cooked as
  a separate `.etex` entry, `<path>#fallback`, packed right after it (built in A3); its texture
  requests it and keeps it resident while it is. On a streaming miss (M9) the texture draws with
  that fallback, so the surface looks blurry rather than missing. Full mips replace it when they
  arrive.
- **Missing models draw nothing.**
- **Jumps.** After a spawn, teleport or level load, the frame waits for the required set instead
  of drawing fallbacks.
- **Freeing.** A block is freed only once `gfx::dma::chain_done(last_used_frame)` is true, so a
  chain in flight never reads freed memory.
- **Deterministic mode.** `Mode::BlockingAtFence` completes every request at the next frame
  fence, so recorded-input smoketests are reproducible.

### 3.1 World sections

Section streaming is what slice v2 exercises.
- A `.ewld` level is split into sections connected by portals.
- Each section lists its assets (textures, models, collision, SFX banks, music) and its
  neighbours.
- The manager prefetches the neighbours of the section the camera is in and evicts sections
  more than one portal away.

## 4. PC load-time conversion

The shared C++ decoders live in `engine/assets/decode/`:
- `gs_swizzle.{hpp,cpp}` (built in A3.1, D-69): the GS memory model (PSMCT32/16, PSMT8/4
  addressing, CSM1), levels decoded from a memory image to linear texels and back; the PC's
  cooked-texture upload and `assets::decode_texture_level` use it.
- `vif_decode.{hpp,cpp}`: cooked VIF batches to vertex and index arrays (strip index stream to
  triangle list).
- `adpcm.{hpp,cpp}`: SPU2 ADPCM to PCM (ported from quake2-ps2's `spu_adpcm.h`).

They serve three purposes: the PC loaders, host unit tests that check cooker output, and
capture comparison in smoketests.
