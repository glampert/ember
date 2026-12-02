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
| `.etex` | GS memory image (doom3-bfg-ps2 GSTX v2 lineage): mips + CSM1 CLUT, PSMT4/8 (CT16/32 allowed); TEX0/MIPTBP cooked relative to block 0 | REF upload, relocated by one add | unswizzle → R8 + palette, or RGBA8 |
| `.emdl` | VIF-packed batches (s16 positions, 4.12 UVs, RGBA8 or normals), batch headers, bounds, materials, skin partitions | REF'd as is | VIF decode → vertex/index buffers |
| `.eanm` | quantized animation tracks | as is | as is |
| `.ewld` | world sections, portals, batches per section, lightmap pages, entity spawns | as is | as is |
| `.ecol` | quantized BVH over collision triangles | as is | as is |
| `.esnd` | SPU2 ADPCM sound bank (loop flags, per-sound headers) | IOP → SPU2 RAM | decode to PCM |
| `.estr` | interleaved ADPCM stream (music, dialog) | streamed by the IOP | streamed decode |
| `.emv` | MPEG-1 video elementary stream + ADPCM audio, 2048-B interleave | IPU | pl_mpeg |
| `.json` | configs, manifests | parsed | parsed |

```cpp
namespace ember::assets {
struct FileHeader { u32 magic; u16 version; u16 flags; u32 payload_bytes; u32 payload_hash; };  // generated
struct AssetId { u64 value; };   // fnv1a64 of the normalized source path, computed by the cooker
enum class AssetType : u8 { Texture, Model, Animation, World, Collision, SoundBank, Stream, Video,
                            Font, Json, Count };
}
```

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

```cpp
namespace ember::assets {
enum class State : u8 { Unloaded, Queued, Loading, Inflating, Converting, Resident, Failed };
enum class Mode : u8 { Streaming, BlockingAtFence };    // BlockingAtFence: deterministic smoketests

struct PackageEntry { AssetId id; AssetType type; u8 compression; u32 offset_sectors; u32 stored_bytes; u32 bytes; };

class Package {           // .epk: header, TOC sorted by AssetId (binary search), entries in access order
public:
    bool open(const char* path, sys::fs::AsyncReader& reader);
    const PackageEntry* find(AssetId id) const;
};

class AssetManager {
public:
    bool init(const Config& config);         // budgets per type, streaming heap size
    bool mount(const char* package_path);
    void unmount(const char* package_path);
    template <typename T> Handle<T> request(AssetId id, sys::fs::Priority priority);  // refcounted
    template <typename T> const T* get(Handle<T> handle) const;   // nullptr until Resident
    State state(AssetId id) const;
    void release(AssetId id);
    void set_mode(Mode mode);
    void update(u32 completed_frame);   // issue reads, inflate, run loaders, enforce budgets, compact heap
};

struct LoadContext { std::span<const u8> data; mem::StreamHandle block; /* ... */ };
struct LoaderTable {                     // one per AssetType; no RTTI
    bool (*load)(LoadContext& context);
    void (*unload)(void* asset);
    void (*relocate)(void* asset, isize delta);   // patch cached addresses after compaction
};
}
```

**Package layout.**
- Entries are 2048-byte aligned (disc sector size) and written in expected access order, so a
  section loads as a few long sequential reads.
- A texture's resident fallback mips (§3) are stored next to the section that first uses it.

**Compression.** Each entry is stored raw or miniz-deflated; the cooker chooses per asset.
- Compression pays off when it saves enough bandwidth on slow devices (USB, disc) to outweigh
  the EE inflate time.
- Data that is REF'd in place (cooked VIF batches, texture images) usually stays raw unless the
  saving is large.
- Inflate runs on the main thread in 32 KiB steps with restart points, as in quake2-ps2's
  `pkz_pack`. It works under a per-frame time budget and writes straight into the destination
  block in the streaming heap.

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
- **Texture fallback.** Each texture's lowest mip chain (≤ 32×32) is a small separate `.etex`
  entry and stays resident while its package is mounted. On a streaming miss the texture draws
  with that fallback, so the surface looks blurry rather than missing. Full mips replace it
  when they arrive.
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
- `gs_swizzle.{hpp,cpp}`: GS memory model (PSMCT32/16, PSMT8/4 swizzle and CSM1) to linear
  indices and palettes.
- `vif_decode.{hpp,cpp}`: cooked VIF batches to vertex and index arrays (strip index stream to
  triangle list).
- `adpcm.{hpp,cpp}`: SPU2 ADPCM to PCM (ported from quake2-ps2's `spu_adpcm.h`).

They serve three purposes: the PC loaders, host unit tests that check cooker output, and
capture comparison in smoketests.
