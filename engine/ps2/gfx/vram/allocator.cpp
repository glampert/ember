// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: allocator.cpp
// Brief: GS memory as free ranges of blocks.
//
// Ported from doom3-bfg-ps2: src/ps2/renderer/world_textures.cpp (TakeRange, GiveRange)
// (docs/reuse.md).
// ================================================================================================

#include "ember/engine/ps2/gfx/vram/allocator.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"

namespace ember::gfx::vram
{
namespace
{

u32 alignment_of(Granularity granularity)
{
    return granularity == Granularity::Page ? gs::kBlocksPerPage : 1;
}

u32 align_up(u32 value, u32 alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

u32 align_down(u32 value, u32 alignment)
{
    return value / alignment * alignment;
}

// Where `blocks` would start in `range`, aligned, from its bottom or its top; false if it cannot.
bool place(const Range& range, u32 blocks, u32 alignment, bool from_top, u32& out_block)
{
    const u32 end = range.begin + range.count;
    if (from_top)
    {
        if (range.count < blocks)
        {
            return false;
        }
        out_block = align_down(end - blocks, alignment);
        return out_block >= range.begin;
    }

    out_block = align_up(range.begin, alignment);
    return out_block + blocks <= end;
}

} // namespace

bool Allocator::init(u32 max_ranges, mem::Tag tag)
{
    EMBER_VERIFY(max_ranges >= 2);
    return m_free.init(max_ranges, tag);
}

void Allocator::shutdown()
{
    m_free.shutdown();
    m_begin = 0;
    m_end = 0;
    m_used = 0;
    m_peak = 0;
}

void Allocator::reset(u32 begin_block, u32 end_block)
{
    EMBER_ASSERT(begin_block <= end_block && end_block <= gs::kVramBlocks);
    m_begin = begin_block;
    m_end = end_block;
    m_used = 0;
    m_free.clear();
    if (end_block > begin_block)
    {
        m_free.push_back({ begin_block, end_block - begin_block });
    }
}

bool Allocator::take(u32 blocks, Granularity granularity, bool from_top, u32& out_block)
{
    EMBER_ASSERT(blocks > 0);
    const u32 alignment = alignment_of(granularity);

    // Best fit from the bottom, first fit from the top.
    u32 best = m_free.size();
    u32 best_block = 0;
    for (u32 step = 0; step < m_free.size(); ++step)
    {
        const u32 index = from_top ? m_free.size() - 1 - step : step;
        u32 block = 0;
        if (!place(m_free[index], blocks, alignment, from_top, block))
        {
            continue;
        }

        if (from_top || best == m_free.size() || m_free[index].count < m_free[best].count)
        {
            best = index;
            best_block = block;
        }
        if (from_top)
        {
            break;
        }
    }

    if (best == m_free.size())
    {
        return false;
    }

    // What is left of the range: below the taken blocks, above them, or both (a split).
    const Range range = m_free[best];
    const Range below{ range.begin, best_block - range.begin };
    const Range above{ best_block + blocks, range.begin + range.count - (best_block + blocks) };

    if (below.count != 0 && above.count != 0)
    {
        if (m_free.full())
        {
            return false; // no room to track the split: as if nothing fitted
        }
        m_free[best] = below;
        m_free.insert(best + 1, above);
    }
    else if (below.count != 0)
    {
        m_free[best] = below;
    }
    else if (above.count != 0)
    {
        m_free[best] = above;
    }
    else
    {
        m_free.erase(best);
    }

    m_used += blocks;
    m_peak = m_used > m_peak ? m_used : m_peak;
    out_block = best_block;
    return true;
}

void Allocator::give(u32 block, u32 blocks)
{
    EMBER_ASSERT(blocks > 0 && block >= m_begin && block + blocks <= m_end && m_used >= blocks);

    u32 at = 0;
    while (at < m_free.size() && m_free[at].begin < block)
    {
        ++at;
    }
    EMBER_ASSERT_MSG(at == m_free.size() || block + blocks <= m_free[at].begin, "VRAM blocks %u given twice", block);
    EMBER_ASSERT_MSG(at == 0 || m_free[at - 1].begin + m_free[at - 1].count <= block, "VRAM blocks %u given twice",
                     block);

    m_used -= blocks;

    const bool joins_below = at > 0 && m_free[at - 1].begin + m_free[at - 1].count == block;
    const bool joins_above = at < m_free.size() && block + blocks == m_free[at].begin;

    if (joins_below && joins_above)
    {
        m_free[at - 1].count += blocks + m_free[at].count;
        m_free.erase(at);
    }
    else if (joins_below)
    {
        m_free[at - 1].count += blocks;
    }
    else if (joins_above)
    {
        m_free[at].begin = block;
        m_free[at].count += blocks;
    }
    else
    {
        // A free range per gap: never more than the allocations, which the capacity covers.
        EMBER_ASSERT_MSG(!m_free.full(), "VRAM free ranges full");
        m_free.insert(at, { block, blocks });
    }
}

void Allocator::copy_from(const Allocator& other)
{
    EMBER_ASSERT(m_free.capacity() >= other.m_free.size());
    m_begin = other.m_begin;
    m_end = other.m_end;
    m_used = other.m_used;
    m_peak = other.m_peak;
    m_free.clear();
    m_free.append(other.free_ranges());
}

u32 Allocator::largest_free_blocks() const
{
    u32 largest = 0;
    for (const Range& range : m_free)
    {
        largest = range.count > largest ? range.count : largest;
    }
    return largest;
}

} // namespace ember::gfx::vram
