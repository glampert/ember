// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: texture_cache.cpp
// Brief: The texture cache: planning, commits, binds, evictions and the uploads they write.
//
// Ported from doom3-bfg-ps2: src/ps2/renderer/world_textures.cpp (Preload, PlanFits, MakeResident,
// Evict) (docs/reuse.md).
// ================================================================================================

#include "ember/engine/ps2/gfx/vram/texture_cache.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/ps2/gfx/gs/gif.hpp"
#include "ember/engine/ps2/gfx/vif/vif.hpp"

namespace ember::gfx::vram
{
namespace
{

// A texture of a page or more is placed on a page; a smaller one on any block.
Granularity granularity_of(const TextureImage& image)
{
    return image.footprint >= gs::kBlocksPerPage ? Granularity::Page : Granularity::Block;
}

constexpr u32 kNone = 0xFFFFFFFFu;

bool is_pinned(std::span<const u32> pinned, u32 texture)
{
    for (const u32 other : pinned)
    {
        if (other == texture)
        {
            return true;
        }
    }
    return false;
}

} // namespace

// ------------------------------------------------------------------------------------------------
// The upload

namespace
{

// A cooked image: one packet, a setup and an IMAGE tag a rectangle (each well under 32767 qwords:
// 64 x 1024 words at most), the last tag's EOP ending it.
void write_cooked_upload(dma::DisplayList& list, const TextureImage& image, u32 block)
{
    EMBER_ASSERT((reinterpret_cast<usize>(image.pixels.data()) & 15u) == 0);

    for (u32 i = 0; i < image.rects.size(); ++i)
    {
        const assets::TextureRect& rect = image.rects[i];
        const u32 qwords = static_cast<u32>(rect.width) * rect.height / 4u;
        EMBER_ASSERT(qwords > 0 && qwords < gs::kMaxGifLoops && rect.qword_offset + qwords <= image.pixels.size());

        const std::span<Qword> head = list.cnt(6, vif::kNop, vif::direct(6));
        gs::GifWriter writer{ head };
        writer.begin_ad();
        writer.set(gs::Reg::BitBltBuf, gs::bitbltbuf(0, 0, gs::Psm::Ct32, block + rect.block, 1, gs::Psm::Ct32));
        writer.set(gs::Reg::TrxPos, gs::trxpos(0, 0, rect.x, rect.y));
        writer.set(gs::Reg::TrxReg, gs::trxreg(rect.width, rect.height));
        writer.set(gs::Reg::TrxDir, gs::trxdir(gs::TransferDir::HostToLocal));
        writer.end_ad();
        writer.tag(gs::image_tag(qwords, false));
        if (i + 1 == image.rects.size())
        {
            writer.finish(); // the last rectangle's tag ends the packet
        }
        EMBER_ASSERT(writer.used() == 6);

        list.ref(&image.pixels[rect.qword_offset], qwords, vif::kNop, vif::direct(qwords));
    }
}

} // namespace

void write_upload(dma::DisplayList& list, const TextureImage& image, u32 block)
{
    if (!image.rects.empty())
    {
        write_cooked_upload(list, image, block);
        return;
    }

    const u32 total = static_cast<u32>(image.pixels.size());
    EMBER_ASSERT(total > 0 && (reinterpret_cast<usize>(image.pixels.data()) & 15u) == 0);

    const u32 first = total < gs::kMaxGifLoops ? total : gs::kMaxGifLoops;

    // The setup and the first chunk's IMAGE tag.
    {
        const std::span<Qword> head = list.cnt(6, vif::kNop, vif::direct(6));
        gs::GifWriter writer{ head };
        writer.begin_ad();
        writer.set(gs::Reg::BitBltBuf, gs::bitbltbuf(0, 0, image.psm, block, image.buffer_width, image.psm));
        writer.set(gs::Reg::TrxPos, gs::trxpos(0, 0, 0, 0));
        writer.set(gs::Reg::TrxReg, gs::trxreg(image.width, image.height));
        writer.set(gs::Reg::TrxDir, gs::trxdir(gs::TransferDir::HostToLocal));
        writer.end_ad();
        writer.tag(gs::image_tag(first, false));
        if (first == total)
        {
            writer.finish(); // the only chunk: its tag ends the packet
        }
        EMBER_ASSERT(writer.used() == 6);
    }

    u32 done = 0;
    while (done < total)
    {
        const u32 count = total - done < gs::kMaxGifLoops ? total - done : gs::kMaxGifLoops;
        if (done > 0)
        {
            const std::span<Qword> tag = list.cnt(1, vif::kNop, vif::direct(1));
            const gs::GifTag image_tag = gs::image_tag(count, done + count == total);
            tag[0].dw[0] = image_tag.lo;
            tag[0].dw[1] = image_tag.hi;
        }
        list.ref(&image.pixels[done], count, vif::kNop, vif::direct(count));
        done += count;
    }
}

void write_texflush(dma::DisplayList& list)
{
    const std::span<Qword> data = list.cnt(2, vif::kNop, vif::direct(2));
    const gs::GifTag tag = gs::ad_tag(1, true);
    data[0].dw[0] = tag.lo;
    data[0].dw[1] = tag.hi;
    data[1].dw[0] = gs::texflush();
    data[1].dw[1] = static_cast<u64>(gs::Reg::TexFlush);
}

// ------------------------------------------------------------------------------------------------
// TextureCache

bool TextureCache::init(u32 max_textures, u32 max_uses, mem::Tag tag)
{
    // Free ranges: one more than the textures resident at most.
    if (!m_slots.init(max_textures, tag) || !m_plan_order.init(max_textures, tag) ||
        !m_uses.init(max_uses, max_textures, tag) || !m_arena.init(max_textures + 2, tag) ||
        !m_simulation.init(max_textures + 2, tag))
    {
        return false;
    }
    m_slots.resize(max_textures);
    m_stats = {};
    m_frame = 0;
    return true;
}

void TextureCache::shutdown()
{
    m_slots.shutdown();
    m_plan_order.shutdown();
    m_uses.shutdown();
    m_arena.shutdown();
    m_simulation.shutdown();
}

void TextureCache::reset(u32 begin_block, u32 end_block)
{
    for (Slot& slot : m_slots)
    {
        slot.resident = false;
    }
    m_arena.reset(begin_block, end_block);
    m_stats.resident_blocks = 0;
}

void TextureCache::add(u32 texture, const TextureImage& image)
{
    EMBER_ASSERT(texture < m_slots.size() && !m_slots[texture].present);
    EMBER_ASSERT(image.footprint > 0 && !image.pixels.empty());

    Slot& slot = m_slots[texture];
    slot = {};
    slot.image = image;
    slot.present = true;
}

void TextureCache::remove(u32 texture)
{
    EMBER_ASSERT(texture < m_slots.size() && m_slots[texture].present);
    Slot& slot = m_slots[texture];
    if (slot.resident)
    {
        // Leaving, not an eviction: not counted.
        m_arena.give(slot.block, slot.image.footprint);
        m_stats.resident_blocks -= slot.image.footprint;
    }
    slot = {};
}

void TextureCache::begin_frame()
{
    ++m_frame;
    m_plan_order.clear();
    m_uses.begin(m_slots.size());

    const u32 resident_blocks = m_stats.resident_blocks;
    m_stats = {};
    m_stats.resident_blocks = resident_blocks;
}

void TextureCache::plan_use(u32 texture)
{
    EMBER_ASSERT(texture < m_slots.size() && m_slots[texture].present);
    m_uses.add(texture);

    Slot& slot = m_slots[texture];
    if (slot.planned_frame != m_frame)
    {
        slot.planned_frame = m_frame;
        m_plan_order.push_back(texture);
    }
}

// Whether the planned textures can be placed, in draw order, into the arena from `start`, the
// ones already resident staying unless it is empty: a simulation on a copy of the free ranges.
bool TextureCache::plan_fits(PlanStart start)
{
    if (start == PlanStart::Empty)
    {
        m_simulation.reset(m_arena.begin_block(), m_arena.end_block());
    }
    else
    {
        m_simulation.copy_from(m_arena);
    }

    if (start == PlanStart::WithoutUnplanned)
    {
        for (u32 texture = 0; texture < m_slots.size(); ++texture)
        {
            const Slot& slot = m_slots[texture];
            if (slot.resident && slot.planned_frame != m_frame)
            {
                m_simulation.give(slot.block, slot.image.footprint);
            }
        }
    }

    for (const u32 texture : m_plan_order)
    {
        const Slot& slot = m_slots[texture];
        u32 block = 0;
        if ((!slot.resident || start == PlanStart::Empty) &&
            !m_simulation.take(slot.image.footprint, granularity_of(slot.image), false, block))
        {
            return false;
        }
    }
    return true;
}

// Makes the plan resident before the frame draws, in its draw order. When textures are missing and
// do not fit as things stand, every texture the frame does not plan leaves first; if they still
// cannot be placed around the ones staying, everything leaves and the plan goes in from an empty
// arena, which packs it without holes. A plan larger than the empty arena is not repacked every
// frame (that would upload the whole arena again): what the frame does not need leaves, and the
// rest come in as their draws do. Nothing of this frame references any texture yet, and the chain
// in flight finishes before this one's uploads run.
void TextureCache::commit(dma::DisplayList& list)
{
    bool missing = false;
    for (const u32 texture : m_plan_order)
    {
        missing = missing || !m_slots[texture].resident;
    }
    if (!missing)
    {
        return;
    }

    if (!plan_fits(PlanStart::AsItStands))
    {
        const bool fits = plan_fits(PlanStart::WithoutUnplanned);
        const bool overflow = !fits && !plan_fits(PlanStart::Empty);

        for (u32 texture = 0; texture < m_slots.size(); ++texture)
        {
            const Slot& slot = m_slots[texture];
            if (slot.resident && (slot.planned_frame != m_frame || (!fits && !overflow)))
            {
                evict(texture);
            }
        }

        m_stats.repacks += fits || overflow ? 0 : 1;
        m_stats.overflows += overflow ? 1 : 0;
    }

    list.flush_a();
    bool uploaded = false;
    for (const u32 texture : m_plan_order)
    {
        if (!m_slots[texture].resident)
        {
            uploaded = make_resident(list, texture, false) || uploaded;
        }
    }
    if (uploaded)
    {
        write_texflush(list);
    }
}

Placement TextureCache::bind(dma::DisplayList& list, u32 texture, std::span<const u32> also_pinned)
{
    EMBER_ASSERT(texture < m_slots.size() && m_slots[texture].present);
    EMBER_ASSERT_MSG(m_uses.current() == UsePlan::kNever || m_uses.current() == texture,
                     "texture %u bound out of the planned order (the plan has %u here)", texture, m_uses.current());

    Slot& slot = m_slots[texture];
    slot.drawn_frame = m_frame;

    if (!slot.resident)
    {
        // An upload mid-frame: FLUSHA waits for the draws before it, whose blocks it may take.
        list.flush_a();
        if (make_resident(list, texture, true, also_pinned))
        {
            write_texflush(list);
        }
        else
        {
            ++m_stats.fallbacks;
        }
    }

    m_uses.advance();
    return { slot.resident, slot.block };
}

// The texture to give up for `pinned`: first the least recently drawn one this frame neither
// planned nor drew (its last readers are earlier chains); then, mid-frame, the one whose next use
// is furthest (UsePlan), never `pinned` or `also_pinned`. kNone when nothing may go.
u32 TextureCache::victim(u32 pinned, std::span<const u32> also_pinned, bool mid_frame)
{
    u32 best = kNone;
    for (u32 texture = 0; texture < m_slots.size(); ++texture)
    {
        const Slot& slot = m_slots[texture];
        if (!slot.resident || texture == pinned || is_pinned(also_pinned, texture) || slot.planned_frame == m_frame ||
            slot.drawn_frame == m_frame)
        {
            continue;
        }
        if (best == kNone || slot.drawn_frame < m_slots[best].drawn_frame)
        {
            best = texture;
        }
    }
    if (best != kNone || !mid_frame)
    {
        return best;
    }

    // Belady: the furthest next use; among equals (textures this frame needs no more), the least
    // recently drawn.
    u32 best_next = 0;
    for (u32 texture = 0; texture < m_slots.size(); ++texture)
    {
        const Slot& slot = m_slots[texture];
        if (!slot.resident || texture == pinned || is_pinned(also_pinned, texture))
        {
            continue;
        }
        const u32 next = m_uses.next_use(texture);
        if (best == kNone || next > best_next || (next == best_next && slot.drawn_frame < m_slots[best].drawn_frame))
        {
            best = texture;
            best_next = next;
        }
    }
    m_stats.pass_evictions += best != kNone ? 1 : 0;
    return best;
}

bool TextureCache::make_resident(dma::DisplayList& list, u32 texture, bool mid_frame, std::span<const u32> also_pinned)
{
    Slot& slot = m_slots[texture];
    const Granularity granularity = granularity_of(slot.image);

    u32 block = 0;
    while (!m_arena.take(slot.image.footprint, granularity, false, block))
    {
        const u32 out = victim(texture, also_pinned, mid_frame);
        if (out == kNone)
        {
            return false;
        }
        evict(out);
    }

    slot.block = block;
    slot.resident = true;
    m_stats.resident_blocks += slot.image.footprint;
    upload(list, slot);
    return true;
}

void TextureCache::evict(u32 texture)
{
    Slot& slot = m_slots[texture];
    EMBER_ASSERT(slot.resident);
    m_arena.give(slot.block, slot.image.footprint);
    slot.resident = false;
    m_stats.resident_blocks -= slot.image.footprint;
    ++m_stats.evictions;
}

void TextureCache::upload(dma::DisplayList& list, const Slot& slot)
{
    write_upload(list, slot.image, slot.block);
    ++m_stats.uploads;
    m_stats.upload_qwords += static_cast<u32>(slot.image.pixels.size());
}

} // namespace ember::gfx::vram
