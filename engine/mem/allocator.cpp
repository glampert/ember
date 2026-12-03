// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: allocator.cpp
// Brief: Arena setup, the held block, realloc, statistics, tracking queries and faults. The tiers'
//        own paths are in allocator_small.cpp and allocator_large.cpp.
//
// Derived from doom3-bfg-ps2: src/ps2/system/heap_allocator.cpp.
// ================================================================================================

#include "ember/engine/mem/allocator.hpp"

#include <cstring>

namespace ember::mem
{

const char* fault_name(Fault fault)
{
    switch (fault)
    {
    case Fault::NotInArena: return "pointer outside the arena";
    case Fault::NotASlot: return "pointer is not a slot of its small page";
    case Fault::DoubleFree: return "double free (not a live allocation)";
    case Fault::LiveSlotReused: return "free list handed out a live slot";
    case Fault::WriteAfterFree: return "written after it was freed";
    }
    return "?";
}

EMBER_COLD_FN bool Allocator::init(void* begin, void* end, usize held_bytes)
{
    const usize first = (reinterpret_cast<usize>(begin) + kPageBytes - 1) & ~static_cast<usize>(kPageBytes - 1);
    const usize last = reinterpret_cast<usize>(end) & ~static_cast<usize>(kPageBytes - 1);

    if (m_base != 0 || last <= first || last - first < 4u * kPageBytes) [[unlikely]]
    {
        return false;
    }

    const usize bytes = last - first;
    const u32 arena_bytes = bytes < kMaxArenaBytes ? static_cast<u32>(bytes) : kMaxArenaBytes;

    // A held range starts at the arena's first byte and leaves it four pages at least.
    if (held_bytes != 0 && (first != reinterpret_cast<usize>(begin) || held_bytes <= kGranule ||
                            held_bytes > arena_bytes - 4u * kPageBytes)) [[unlikely]]
    {
        return false;
    }

    m_base = first;
    m_bytes = arena_bytes;
    m_small_low = m_bytes;
    m_peak_committed = 0;
    m_held_block_bytes = 0;
    init_small();
    init_large();

    if (held_bytes != 0 && !hold_first(static_cast<u32>(held_bytes))) [[unlikely]]
    {
        m_base = 0;
        return false;
    }

    return true;
}

EMBER_COLD_FN usize Allocator::release_held()
{
    const u32 bytes = m_held_block_bytes;

    if (bytes == 0)
    {
        return 0;
    }

    m_held_block_bytes = 0;
    release_block(m_large.begin);
    return bytes;
}

void Allocator::update_peak()
{
    const u32 committed = m_bytes - (m_small_low - m_large_top) - m_large.begin;

    if (committed > m_peak_committed)
    {
        m_peak_committed = committed;
    }
}

usize Allocator::usable_size(const void* pointer) const
{
    if (is_small(pointer))
    {
        return kSmallClasses.bytes[page_of(pointer)->size_class];
    }

    const u32 offset = static_cast<u32>(reinterpret_cast<usize>(pointer) - kBlockHeaderBytes - m_base);
    return block_size(offset) - kBlockHeaderBytes;
}

void* Allocator::realloc(void* pointer, usize size, usize alignment, u8 tag, usize* old_backing, usize* new_backing)
{
    EMBER_ASSERT_MSG(alignment >= 4 && (alignment & (alignment - 1)) == 0,
                     "heap alignment must be a power of two from 4");

    const usize usable = usable_size(pointer);

    if (is_small(pointer))
    {
        const u32 size_class = page_of(pointer)->size_class;
        *old_backing = kSmallClasses.bytes[size_class];

        // Stays when the request maps to the same class; a smaller class takes less memory.
        if (small_class_for(size, alignment) == size_class)
        {
            *new_backing = *old_backing;

#if EMBER_ENABLE_MEM_TRACKING
            u8* shadow = shadow_of(page_of(pointer), pointer);
            shadow[0] = tag;
            shadow[1] = static_cast<u8>(*old_backing - size);
#endif // EMBER_ENABLE_MEM_TRACKING

            return pointer;
        }
    }
    else
    {
        *old_backing = usable + kBlockHeaderBytes;
        const bool aligned = (reinterpret_cast<usize>(pointer) & (alignment - 1)) == 0;

        if (size > kSmallMaxBytes && aligned && resize_large_in_place(pointer, size))
        {
            *new_backing = usable_size(pointer) + kBlockHeaderBytes;

#if EMBER_ENABLE_MEM_TRACKING
            BlockHeader* block =
                static_cast<BlockHeader*>(static_cast<void*>(static_cast<u8*>(pointer) - kBlockHeaderBytes));
            block->requested = static_cast<u32>(size);
            block->tag = tag;
#endif // EMBER_ENABLE_MEM_TRACKING

            return pointer;
        }
    }

    void* moved = alloc(size, alignment, tag, new_backing);

    if (moved == nullptr) [[unlikely]]
    {
        return nullptr;
    }

    std::memcpy(moved, pointer, usable < size ? usable : size);
    free(pointer);
    return moved;
}

TierStats Allocator::tier_stats() const
{
    TierStats stats{};
    stats.arena_bytes = m_bytes;
    stats.gap_bytes = m_small_low - m_large_top;
    stats.committed_bytes = m_bytes - stats.gap_bytes - m_large.begin;
    stats.peak_committed_bytes = m_peak_committed;
    stats.small_pages = m_small.pages;
    stats.small_free_pages = m_small.free_page_count;
    stats.small_borrowed_pages = m_small.borrowed_pages;
    stats.small_slot_bytes = m_small.slot_bytes;
    stats.large_bytes = m_large_top - m_large.begin;
    stats.large_free_bytes = m_large.free_bytes;
    stats.largest_free_block = largest_free_block();
    stats.metadata_bytes = m_small.metadata_bytes;
    return stats;
}

bool Allocator::tracking(const void* pointer, u8* tag, usize* requested) const
{
#if EMBER_ENABLE_MEM_TRACKING
    if (!owns(pointer)) [[unlikely]]
    {
        fault(Fault::NotInArena, pointer, 0);
        return false;
    }

    if (is_small(pointer))
    {
        const u8* shadow = shadow_of(page_of(pointer), pointer);
        const u32 bytes = kSmallClasses.bytes[page_of(pointer)->size_class];

        if (shadow == nullptr) [[unlikely]]
        {
            return false;
        }

        if (shadow[1] == kFreeSlack) [[unlikely]]
        {
            fault(Fault::DoubleFree, pointer, bytes);
            return false;
        }

        *tag = shadow[0];
        *requested = bytes - shadow[1];
        return true;
    }

    const BlockHeader* block =
        static_cast<const BlockHeader*>(static_cast<const void*>(static_cast<const u8*>(pointer) - kBlockHeaderBytes));

    if (!is_live_block(block)) [[unlikely]]
    {
        fault(Fault::DoubleFree, pointer, 0);
        return false;
    }

    *tag = static_cast<u8>(block->tag);
    *requested = block->requested;
    return true;
#else  // EMBER_ENABLE_MEM_TRACKING
    *tag = 0;
    *requested = usable_size(pointer);
    return true;
#endif // EMBER_ENABLE_MEM_TRACKING
}

void Allocator::set_fault_handler(FaultHandler handler, void* user)
{
    m_fault_handler = handler;
    m_fault_user = user;
}

EMBER_COLD_FN void Allocator::fault(Fault kind, const void* address, u32 detail) const
{
    if (m_fault_handler != nullptr)
    {
        m_fault_handler(m_fault_user, kind, address, detail);
        return;
    }

    fatal_error("heap: %p: %s (%u)", address, fault_name(kind), detail);
}

} // namespace ember::mem
