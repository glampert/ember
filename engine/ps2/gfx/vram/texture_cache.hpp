// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: texture_cache.hpp
// Brief: The texture cache (rendering.md §1.5), host-safe: textures live in EE RAM, and VRAM is a
//        per-frame staging area. Each frame plans its textures in draw order, commits the plan
//        before it draws (uploading what is missing, evicting or repacking when it will not fit),
//        then binds each texture as its draw comes; a texture that still finds no room is placed
//        then, evicting the one whose next use is furthest (UsePlan). Uploads are written into the
//        frame's display list: FLUSHA, the transfer's A+D setup, the pixels REF'd from their EE copy
//        by DIRECT, TEXFLUSH. The GS runs the chain in order, so overwriting blocks an earlier draw
//        used is safe once FLUSHA has waited for that draw's kick.
//
//   cache.begin_frame();
//   cache.plan_use(a); cache.plan_use(b); cache.plan_use(a); // the frame's draws, in order
//   cache.commit(list);
//   const vram::Placement at = cache.bind(list, a);          // each draw, in the same order
//   if (at.resident) { ... TEX0 at at.block ... } else { ... draw untextured ... }
//
// Ported from doom3-bfg-ps2: src/ps2/renderer/world_textures.cpp (Preload, PlanFits, MakeResident,
// Evict) (docs/reuse.md); its materials, sky, streaming and lightmap pages are not.
// ================================================================================================
#pragma once

#include "ember/engine/assets/formats/generated/texture.hpp"
#include "ember/engine/containers/array.hpp"
#include "ember/engine/ps2/gfx/dma/display_list.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"
#include "ember/engine/ps2/gfx/vram/allocator.hpp"
#include "ember/engine/ps2/gfx/vram/use_plan.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::gfx::vram
{

// What the cache uploads for a texture: its EE copy (16-byte aligned, written back from the
// D-cache, unchanged while the cache has it) and where it lies in GS memory. A cooked texture's
// copy is its memory image as PSMCT32 rectangles (`rects`, D-69): uploaded at DBW 1, they put its
// `footprint` blocks at the placement unchanged, every level included.
struct TextureImage
{
    std::span<const Qword> pixels;
    std::span<const assets::TextureRect> rects; // a cooked texture's; empty for a runtime one
    gs::Psm psm = gs::Psm::Ct32;
    u32 width = 0;
    u32 height = 0;
    u32 buffer_width = 1; // TBW, in 64 texels
    u32 footprint = 0;    // blocks, from the far corner (gs::texture_footprint_blocks)
};

struct Placement
{
    bool resident = false;
    u32 block = 0; // TBP, when resident
};

// Counted per frame (begin_frame resets them).
struct CacheStats
{
    u32 uploads = 0;
    u32 upload_qwords = 0;
    u32 evictions = 0;      // every eviction, mid-frame ones included
    u32 pass_evictions = 0; // mid-frame, by the furthest next use
    u32 repacks = 0;        // the arena emptied and refilled with the plan
    u32 overflows = 0;      // a plan larger than the empty arena
    u32 fallbacks = 0;      // binds that found no room: the draw goes untextured
    u32 resident_blocks = 0;
};

class TextureCache final
{
public:
    TextureCache() = default;
    TextureCache(const TextureCache&) = delete;
    TextureCache& operator=(const TextureCache&) = delete;

    // `max_textures`: the slots (the renderer's texture indices); `max_uses`: a frame's draws.
    bool init(u32 max_textures, u32 max_uses, mem::Tag tag);
    void shutdown();

    // The arena: [begin_block, end_block). Nothing is resident afterwards (init, a mode restart).
    void reset(u32 begin_block, u32 end_block);

    void add(u32 texture, const TextureImage& image);
    void remove(u32 texture); // leaves VRAM; its EE copy may go once the chain that last uploaded it is done
    bool present(u32 texture) const { return m_slots[texture].present; }
    bool resident(u32 texture) const { return m_slots[texture].resident; }

    void begin_frame();
    void plan_use(u32 texture);
    void commit(dma::DisplayList& list);
    // `also_pinned`: textures bound earlier for the same draw (a material's colour map while its
    // normal map binds), which an upload for `texture` may not evict either.
    Placement bind(dma::DisplayList& list, u32 texture, std::span<const u32> also_pinned = {});

    const CacheStats& stats() const { return m_stats; }
    const Allocator& arena() const { return m_arena; }

private:
    struct Slot
    {
        TextureImage image;
        u32 block = 0;
        u32 planned_frame = 0; // the frame that planned it last
        u32 drawn_frame = 0;   // the frame that bound it last
        bool present = false;
        bool resident = false;
    };

    enum class PlanStart : u8
    {
        AsItStands,
        WithoutUnplanned,
        Empty,
    };

    bool plan_fits(PlanStart start);
    bool make_resident(dma::DisplayList& list, u32 texture, bool mid_frame, std::span<const u32> also_pinned = {});
    u32 victim(u32 pinned, std::span<const u32> also_pinned, bool mid_frame);
    void evict(u32 texture);
    void upload(dma::DisplayList& list, const Slot& slot);

    Array<Slot> m_slots;
    Array<u32> m_plan_order; // the frame's textures, each once, in first-use order
    UsePlan m_uses;
    Allocator m_arena;
    Allocator m_simulation; // plan_fits' copy of the arena
    CacheStats m_stats;
    u32 m_frame = 0;
};

// The GS transfer that uploads `image` to `block`, written into `list`: a CNT with DIRECT of the
// A+D setup (BITBLTBUF, TRXPOS, TRXREG, TRXDIR) and the first IMAGE tag, then the pixels REF'd by
// DIRECT in chunks of at most 32767 qwords (an IMAGE tag's NLOOP), each after its own IMAGE tag; the
// last tag ends the packet (EOP). A cooked image sends each rectangle so: its setup (BITBLTBUF at
// `block` + the rectangle's, DBW 1, PSMCT32) and IMAGE tag, then its words REF'd. FLUSHA before and
// TEXFLUSH after are the caller's.
void write_upload(dma::DisplayList& list, const TextureImage& image, u32 block);

// A TEXFLUSH, as a DIRECT of its own.
void write_texflush(dma::DisplayList& list);

} // namespace ember::gfx::vram
