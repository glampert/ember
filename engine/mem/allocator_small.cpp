// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: allocator_small.cpp
// Brief: The small tier's slow paths. Pages come from the free-page list, then the gap below the
//        lowest small page, then the large tier; a released page at the frontier gives the gap
//        back. Tracking builds keep a {tag, slack} shadow per slot and poison free slots.
//
// Derived from doom3-bfg-ps2: src/ps2/system/heap_small.cpp.
// ================================================================================================

#include "ember/engine/bits.hpp"
#include "ember/engine/mem/allocator.hpp"

#include <cstring>

namespace ember::mem
{
#if EMBER_ENABLE_MEM_TRACKING
namespace
{

u32* words_of(void* memory)
{
    return static_cast<u32*>(memory);
}

} // namespace
#endif // EMBER_ENABLE_MEM_TRACKING

EMBER_COLD_FN void Allocator::init_small()
{
    m_small = SmallState{};

    for (u32 size_class = 0; size_class < kSmallClassCount; ++size_class)
    {
        m_small.partial[size_class] = kNoPage;
        m_small.empty_page[size_class] = kNoPage;
    }

    std::memset(m_small_bitmap, 0, sizeof(m_small_bitmap));
    std::memset(m_free_bitmap, 0, sizeof(m_free_bitmap));
}

void Allocator::set_bit(u32* bitmap, u32 index, bool set)
{
    const u32 bit = 1u << (index & 31u);

    if (set)
    {
        bitmap[index >> 5] |= bit;
    }
    else
    {
        bitmap[index >> 5] &= ~bit;
    }
}

void Allocator::push_partial(SmallPage* page)
{
    const u16 index = page_index(page);
    const u16 head = m_small.partial[page->size_class];

    page->prev = kNoPage;
    page->next = head;

    if (head != kNoPage)
    {
        page_at(head)->prev = index;
    }

    m_small.partial[page->size_class] = index;
}

void Allocator::unlink_partial(SmallPage* page)
{
    if (page->prev != kNoPage)
    {
        page_at(page->prev)->next = page->next;
    }
    else
    {
        m_small.partial[page->size_class] = page->next;
    }

    if (page->next != kNoPage)
    {
        page_at(page->next)->prev = page->prev;
    }
}

u16 Allocator::new_page(u32 size_class)
{
    const u32 bytes = kSmallClasses.bytes[size_class];
    const u32 capacity = kSmallClasses.capacity[size_class];

#if EMBER_ENABLE_MEM_TRACKING
    // Only tracking builds need the shadow, so they run out slightly sooner than the others.
    u8* shadow = static_cast<u8*>(alloc_large(capacity * 2u, 4));

    if (shadow == nullptr) [[unlikely]]
    {
        return kNoPage;
    }
#endif // EMBER_ENABLE_MEM_TRACKING

    SmallPage* page = nullptr;
    u8 flags = 0;

    if (m_small.free_page_count != 0)
    {
        page = take_free_page();
    }
    else if (m_small_low - m_large_top >= kPageBytes)
    {
        m_small_low -= kPageBytes;
        page = reinterpret_cast<SmallPage*>(m_base + m_small_low);
        update_peak();
    }
    else
    {
        // The gap is spent; a page-aligned block from the large tier serves instead.
        page = static_cast<SmallPage*>(alloc_large(kPageBytes, kPageBytes));

        if (page == nullptr) [[unlikely]]
        {
#if EMBER_ENABLE_MEM_TRACKING
            free_large(shadow);
#endif // EMBER_ENABLE_MEM_TRACKING
            return kNoPage;
        }

        flags = kPageBorrowed;
        ++m_small.borrowed_pages;
    }

#if EMBER_ENABLE_MEM_TRACKING
    for (u32 slot = 0; slot < capacity; ++slot)
    {
        shadow[slot * 2u] = 0;
        shadow[slot * 2u + 1u] = kFreeSlack;
    }

    page->shadow = static_cast<u32>(reinterpret_cast<usize>(shadow) - m_base);
    m_small.metadata_bytes += static_cast<u32>(usable_size(shadow)) + kBlockHeaderBytes;

    // Every free slot is poisoned, so the first allocation of each is checked like any reuse.
    u32* const words = words_of(page);

    for (u32 word = kSmallPageHeaderBytes / 4; word < kPageBytes / 4; ++word)
    {
        words[word] = kFreedPattern;
    }
#else  // EMBER_ENABLE_MEM_TRACKING
    page->shadow = 0;
#endif // EMBER_ENABLE_MEM_TRACKING

    // Thread every slot onto the free list in address order; the last link is 0.
    u8* const base = reinterpret_cast<u8*>(page);
    u32 offset = kSmallPageHeaderBytes;

    for (u32 slot = 0; slot < capacity; ++slot)
    {
        const u32 next = slot + 1 < capacity ? offset + bytes : 0;
        *static_cast<u16*>(static_cast<void*>(base + offset)) = static_cast<u16>(next);
        offset += bytes;
    }

    page->free_head = static_cast<u16>(kSmallPageHeaderBytes);
    page->used = 0;
    page->size_class = static_cast<u8>(size_class);
    page->flags = flags;
    page->reserved = 0;
    push_partial(page);
    set_bit(m_small_bitmap, page_index(page), true);

    ++m_small.pages;
    m_small.slot_bytes += capacity * bytes;
    return page_index(page);
}

// The highest free page: low ones stay free longest, so the frontier can rise past them.
SmallPage* Allocator::take_free_page()
{
    u32 word = ((m_bytes >> kPageShift) - 1) >> 5;

    while (m_free_bitmap[word] == 0)
    {
        --word;
    }

    const u32 index = word * 32u + highest_bit_index(m_free_bitmap[word]);
    set_bit(m_free_bitmap, index, false);
    --m_small.free_page_count;
    return page_at(static_cast<u16>(index));
}

// A page just lost its last live slot. Each class keeps one empty page listed so that a burst of
// frees and allocations does not cycle pages; it keeps the higher one, the lower one goes. A page
// borrowed from the large tier always goes back, since it pins that tier's memory.
void Allocator::retire_page(SmallPage* page)
{
    const u32 size_class = page->size_class;
    const u16 index = page_index(page);
    const u16 kept = m_small.empty_page[size_class];

    if ((page->flags & kPageBorrowed) != 0)
    {
        release_page(page);
        return;
    }

    if (kept == kNoPage)
    {
        m_small.empty_page[size_class] = index;
        return;
    }

    if (index < kept)
    {
        release_page(page);
        return;
    }

    m_small.empty_page[size_class] = index;
    release_page(page_at(kept));
}

void Allocator::release_page(SmallPage* page)
{
    EMBER_ASSERT_MSG(page->used == 0, "heap released a small page with live slots");

    // Its free slots keep it on the class's partial list until now.
    const u16 index = page_index(page);
    unlink_partial(page);
    set_bit(m_small_bitmap, index, false);
    --m_small.pages;
    m_small.slot_bytes -=
        static_cast<u32>(kSmallClasses.capacity[page->size_class]) * kSmallClasses.bytes[page->size_class];

#if EMBER_ENABLE_MEM_TRACKING
    void* const shadow = reinterpret_cast<void*>(m_base + page->shadow);
    m_small.metadata_bytes -= static_cast<u32>(usable_size(shadow)) + kBlockHeaderBytes;
    free_large(shadow);
#endif // EMBER_ENABLE_MEM_TRACKING

    if ((page->flags & kPageBorrowed) != 0)
    {
        --m_small.borrowed_pages;
        free_large(page);
        return;
    }

    if ((static_cast<u32>(index) << kPageShift) != m_small_low)
    {
        set_bit(m_free_bitmap, index, true);
        ++m_small.free_page_count;
        return;
    }

    // The lowest page: the frontier rises past it and past every free page right above it.
    m_small_low += kPageBytes;

    while (m_small_low < m_bytes)
    {
        const u32 above = m_small_low >> kPageShift;

        if (((m_free_bitmap[above >> 5] >> (above & 31u)) & 1u) == 0)
        {
            break;
        }

        set_bit(m_free_bitmap, above, false);
        --m_small.free_page_count;
        m_small_low += kPageBytes;
    }
}

#if EMBER_ENABLE_MEM_TRACKING

// The slot's {tag, slack} pair, or nullptr (after a fault) for a pointer that is not a slot.
u8* Allocator::shadow_of(const SmallPage* page, const void* slot) const
{
    const u32 offset = static_cast<u32>(reinterpret_cast<usize>(slot) - reinterpret_cast<usize>(page));
    const u32 bytes = kSmallClasses.bytes[page->size_class];

    if (offset < kSmallPageHeaderBytes || (offset - kSmallPageHeaderBytes) % bytes != 0 ||
        (offset - kSmallPageHeaderBytes) / bytes >= kSmallClasses.capacity[page->size_class]) [[unlikely]]
    {
        fault(Fault::NotASlot, slot, bytes);
        return nullptr;
    }

    return reinterpret_cast<u8*>(m_base + page->shadow) + (offset - kSmallPageHeaderBytes) / bytes * 2u;
}

void Allocator::track_small(void* slot, usize size, u8 tag)
{
    const SmallPage* page = page_of(slot);
    const u32 bytes = kSmallClasses.bytes[page->size_class];
    u8* const shadow = shadow_of(page, slot);

    if (shadow == nullptr) [[unlikely]]
    {
        return;
    }

    if (shadow[1] != kFreeSlack) [[unlikely]]
    {
        fault(Fault::LiveSlotReused, slot, bytes);
    }

    // The first word held the free-list link; the rest must still be poisoned.
    u32* const words = words_of(slot);

    for (u32 word = 1; word < bytes / 4; ++word)
    {
        if (words[word] != kFreedPattern) [[unlikely]]
        {
            fault(Fault::WriteAfterFree, slot, word);
            break;
        }
    }

    for (u32 word = 0; word < bytes / 4; ++word)
    {
        words[word] = kFreshPattern;
    }

    shadow[0] = tag;
    shadow[1] = static_cast<u8>(bytes - size);
}

bool Allocator::untrack_small(void* slot, u8* tag, usize* requested)
{
    const SmallPage* page = page_of(slot);
    const u32 bytes = kSmallClasses.bytes[page->size_class];
    u8* const shadow = shadow_of(page, slot);

    if (shadow == nullptr) [[unlikely]]
    {
        return false;
    }

    if (shadow[1] == kFreeSlack) [[unlikely]]
    {
        fault(Fault::DoubleFree, slot, bytes);
        return false;
    }

    *tag = shadow[0];
    *requested = bytes - shadow[1];
    shadow[1] = kFreeSlack;

    u32* const words = words_of(slot);

    for (u32 word = 0; word < bytes / 4; ++word)
    {
        words[word] = kFreedPattern;
    }

    return true;
}

#endif // EMBER_ENABLE_MEM_TRACKING

} // namespace ember::mem
