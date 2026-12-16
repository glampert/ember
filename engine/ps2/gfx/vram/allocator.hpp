// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: allocator.hpp
// Brief: GS memory as free ranges of 256-byte blocks (rendering.md §1.5), host-safe. A take is
//        best fit from the bottom (the smallest range that holds it, at its lowest aligned start) or
//        first fit from the top (the highest range, at its highest aligned start); a give coalesces
//        with its neighbours. Page granularity aligns the start to a page (32 blocks): textures of a
//        page or more; block granularity leaves it anywhere: small textures and CLUTs.
//
//   vram::Allocator arena;
//   arena.init(64, mem::Tag::Textures);
//   arena.reset(begin_block, end_block);
//   u32 block = 0;
//   if (arena.take(footprint, vram::Granularity::Page, false, block)) { ... arena.give(block, footprint); }
//
// Ported from doom3-bfg-ps2: src/ps2/renderer/world_textures.cpp (TakeRange, GiveRange) and
// vram.{h,cpp} (docs/reuse.md); the page alignment is new.
// ================================================================================================
#pragma once

#include "ember/engine/containers/array.hpp"
#include "ember/engine/mem/tag.hpp"
#include "ember/engine/types.hpp"

namespace ember::gfx::vram
{

enum class Granularity : u8
{
    Block, // any block
    Page,  // a page's first block
};

struct Range
{
    u32 begin = 0;
    u32 count = 0;
};

class Allocator final
{
public:
    Allocator() = default;
    Allocator(const Allocator&) = delete;
    Allocator& operator=(const Allocator&) = delete;

    // `max_ranges`: the free ranges it can track; fragmentation needs one more than the live
    // allocations at most.
    bool init(u32 max_ranges, mem::Tag tag);
    void shutdown();

    // Everything in [begin_block, end_block) free, the used and peak counts kept.
    void reset(u32 begin_block, u32 end_block);

    // `blocks` from a free range; false, with nothing changed, when none holds them.
    bool take(u32 blocks, Granularity granularity, bool from_top, u32& out_block);
    void give(u32 block, u32 blocks);

    // This allocator's free ranges set to `other`'s: a simulation's starting point.
    void copy_from(const Allocator& other);

    u32 begin_block() const { return m_begin; }
    u32 end_block() const { return m_end; }
    u32 capacity_blocks() const { return m_end - m_begin; }
    u32 used_blocks() const { return m_used; }
    u32 peak_blocks() const { return m_peak; }
    u32 largest_free_blocks() const;
    std::span<const Range> free_ranges() const { return { m_free.data(), m_free.size() }; }

private:
    Array<Range> m_free; // sorted by begin, never adjacent
    u32 m_begin = 0;
    u32 m_end = 0;
    u32 m_used = 0;
    u32 m_peak = 0;
};

} // namespace ember::gfx::vram
