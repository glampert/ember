// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: allocator.hpp
// Brief: The general heap's two tiers over one arena. Requests up to 256 bytes take headerless
//        slots in 4 KiB pages of one size class, carved down from the arena's top; larger ones take
//        a TLSF block with an 8-byte header, carved up from its bottom. The gap between them serves
//        whichever tier needs it.
//
// Portable: no platform code beyond count_leading_zeros(). The process heap (engine/mem/heap.cpp)
// owns one instance; tests build their own over a buffer. Not thread-safe.
//
// Tracking builds (EMBER_ENABLE_MEM_TRACKING) keep each allocation's tag and requested size in the
// allocator's own records (a per-page shadow array for slots, a 16-byte block header), poison freed
// memory with 0xDEADBEEF and fresh memory with 0xCDCDCDCD, and check the poison on reuse. A failed
// check calls the fault handler: by default a fatal_error naming the address; tests install one
// that records the fault, and the allocator then abandons the operation.
//
// Derived from doom3-bfg-ps2: src/ps2/system/heap_allocator.h (and the .cpp files beside it),
// docs/plans/HEAP_ALLOCATOR.md.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/types.hpp"

#include <bit>

namespace ember::mem
{

// ------------------------------------------------------------------------------------------------
// Layout constants
// ------------------------------------------------------------------------------------------------

constexpr u32 kPageShift = 12;
constexpr u32 kPageBytes = 1u << kPageShift;

// EMBER_MEM_ARENA_MB comes from CMake (32-255; D-36). Page indices are 16 bits.
constexpr u32 kMaxArenaBytes = static_cast<u32>(EMBER_MEM_ARENA_MB) * 1024u * 1024u;
constexpr u32 kMaxPages = kMaxArenaBytes >> kPageShift;

// Every large payload, and every small class whose size is a multiple of 16, is 16-aligned.
constexpr u32 kGranule = 16;

constexpr u32 kSmallMaxBytes = 256;
constexpr u32 kSmallClassCount = 48;
constexpr u32 kSmallPageHeaderBytes = 16;

#if EMBER_ENABLE_MEM_TRACKING
constexpr u32 kBlockHeaderBytes = 16;
#else  // EMBER_ENABLE_MEM_TRACKING
constexpr u32 kBlockHeaderBytes = 8;
#endif // EMBER_ENABLE_MEM_TRACKING

// Fill patterns: freed memory, and memory handed out but not yet written. Both are odd, so a stale
// pointer read from either faults on its first word access.
constexpr u32 kFreedPattern = 0xDEADBEEFu;
constexpr u32 kFreshPattern = 0xCDCDCDCDu;

constexpr u16 kNoPage = 0xFFFF;
constexpr u32 kNoBlock = 0xFFFFFFFFu;

static_assert(kMaxPages < kNoPage, "page indices are 16 bits");

// Flags in a block's size word, and the tracking builds' header magic.
constexpr u32 kBlockFree = 1;
constexpr u32 kBlockPrevFree = 2;
constexpr u16 kBlockMagic = 0xB10C;

// A slot's shadow is {tag, slack}: slack is the class size less the requested size, under 16 for
// every request, so this value marks a free slot.
constexpr u8 kFreeSlack = 0xFF;

// The tag byte the process heap gives C library allocations (outside mem::Tag's range).
constexpr u8 kLibcTag = 0xFF;

// ------------------------------------------------------------------------------------------------
// Small size classes
// ------------------------------------------------------------------------------------------------

// 4-byte steps to 128 and 8-byte steps to 256 (48 classes), measured on doom3-bfg-ps2's retail
// boot. Slots sit at page + 16 + i * size, so a class is aligned to its size's lowest set bit,
// capped at 16.
struct SmallClassTable
{
    u16 bytes[kSmallClassCount];
    u16 capacity[kSmallClassCount];
    u8 alignment[kSmallClassCount];
    u8 for_size[3][kSmallMaxBytes / 4 + 1]; // alignment 4, 8, 16; index (size + 3) / 4
};

constexpr SmallClassTable make_small_class_table()
{
    SmallClassTable table{};
    u32 count = 0;

    for (u32 bytes = 4; bytes <= kSmallMaxBytes; bytes += bytes < 128 ? 4u : 8u)
    {
        const u32 low_bit = bytes & (0u - bytes);
        table.bytes[count] = static_cast<u16>(bytes);
        table.capacity[count] = static_cast<u16>((kPageBytes - kSmallPageHeaderBytes) / bytes);
        table.alignment[count] = static_cast<u8>(low_bit < kGranule ? low_bit : kGranule);
        ++count;
    }

    for (u32 level = 0; level < 3; ++level)
    {
        const u32 alignment = 4u << level;

        for (u32 index = 0; index <= kSmallMaxBytes / 4; ++index)
        {
            const u32 size = index * 4;
            u32 size_class = 0;

            while (size_class < kSmallClassCount &&
                   (table.bytes[size_class] < size || table.alignment[size_class] < alignment))
            {
                ++size_class;
            }

            table.for_size[level][index] = static_cast<u8>(size_class);
        }
    }

    return table;
}

inline constexpr SmallClassTable kSmallClasses = make_small_class_table();

static_assert(kSmallClasses.bytes[kSmallClassCount - 1] == kSmallMaxBytes);
static_assert(kSmallClasses.for_size[2][kSmallMaxBytes / 4] == kSmallClassCount - 1);

// The small class for a request, or kSmallClassCount when it goes to the large tier.
constexpr u32 small_class_for(usize size, usize alignment)
{
    if (size > kSmallMaxBytes || alignment > kGranule)
    {
        return kSmallClassCount;
    }

    return kSmallClasses.for_size[alignment >> 3][(size + 3) >> 2];
}

// ------------------------------------------------------------------------------------------------
// In-band records
// ------------------------------------------------------------------------------------------------

// The first 16 bytes of each small page; slots follow. Links are page indices, so the layout is the
// same on the host and the EE.
struct SmallPage
{
    u16 free_head; // page offset of the first free slot, 0 for none (the header is at 0)
    u16 used;      // live slots
    u8 size_class;
    u8 flags;
    u16 prev; // the class's partial list
    u16 next;
    u16 reserved;
    u32 shadow; // tracking builds: arena offset of one {tag, slack} pair per slot
};

static_assert(sizeof(SmallPage) == kSmallPageHeaderBytes);

// Sits right before every large payload. Sizes include the header and are multiples of kGranule;
// the low bits hold the flags. A free block's two free-list links sit 8 bytes in.
struct BlockHeader
{
    u32 prev_phys; // arena offset of the block below, kNoBlock for the first
    u32 size_flags;
#if EMBER_ENABLE_MEM_TRACKING
    u32 requested;
    u16 tag;
    u16 magic;
#endif // EMBER_ENABLE_MEM_TRACKING
};

static_assert(sizeof(BlockHeader) == kBlockHeaderBytes);

// ------------------------------------------------------------------------------------------------
// Statistics and faults
// ------------------------------------------------------------------------------------------------

struct TierStats
{
    usize arena_bytes;
    usize committed_bytes; // the arena less the gap
    usize peak_committed_bytes;
    usize gap_bytes;
    usize small_pages;          // pages holding slots, borrowed ones included
    usize small_free_pages;     // released pages above the frontier, ready for any class
    usize small_borrowed_pages; // taken from the large tier when the gap ran out
    usize small_slot_bytes;     // capacity of every slot in small pages
    usize large_bytes;          // the large tier's span, free blocks included
    usize large_free_bytes;
    usize largest_free_block;
    usize metadata_bytes; // tracking builds: the small pages' shadow arrays
};

// What a free gives back to the ledger. Without tracking, `requested` is the backing size and
// `tag` is 0. `ok` is false only when a tracking check failed and a test's fault handler returned.
struct Released
{
    usize backing;
    usize requested;
    u8 tag;
    bool ok;
};

enum class Fault : u8
{
    NotInArena,     // free/query of a pointer outside the arena (foreign free)
    NotASlot,       // a pointer into a small page that is not a slot's start
    DoubleFree,     // free of a free small slot or of a block that is not live
    LiveSlotReused, // the free list handed out a slot that is still live (corrupt free list)
    WriteAfterFree, // poison changed in a free slot or block before it was reused
};

const char* fault_name(Fault fault);

// `detail` is the offending word's index for WriteAfterFree, the slot or block size otherwise.
using FaultHandler = void (*)(void* user, Fault fault, const void* address, u32 detail);

// ------------------------------------------------------------------------------------------------
// Allocator
// ------------------------------------------------------------------------------------------------

// Alignments are powers of two from 4. A caller's mistake (an alignment that is not a power of two,
// use before init) is an EMBER_ASSERT, as on any per-frame path.
class Allocator final
{
public:
    constexpr Allocator() = default;

    Allocator(const Allocator&) = delete;
    Allocator& operator=(const Allocator&) = delete;

    // Takes [begin, end), at most kMaxArenaBytes once its start is rounded up to a page. Nonzero
    // `held_bytes` keeps the arena's first bytes untouched, as one used large block, until
    // release_held(): `begin` must then be page-aligned, and the block's header overwrites the
    // first 16 of those bytes, so the caller leaves them spare.
    EMBER_COLD_FN bool init(void* begin, void* end, usize held_bytes = 0);

    // Returns the held block to the large tier and its bytes; 0 when nothing is held.
    EMBER_COLD_FN usize release_held();

    bool is_initialized() const { return m_base != 0; }
    bool owns(const void* pointer) const { return reinterpret_cast<usize>(pointer) - m_base < m_bytes; }

    // Null when the arena has no room. `backing` receives the bytes the allocation occupies.
    void* alloc(usize size, usize alignment, u8 tag, usize* backing);
    Released free(void* pointer);

    // Keeps the block when the new size fits it; otherwise moves the data. Null leaves `pointer`
    // live. For the C library's realloc.
    void* realloc(void* pointer, usize size, usize alignment, u8 tag, usize* old_backing, usize* new_backing);

    usize usable_size(const void* pointer) const;
    TierStats tier_stats() const;

    // The tag and requested size of a live allocation. Tracking builds check the pointer (a fault
    // for anything else returns false); otherwise the tag is 0 and the size is the usable size.
    bool tracking(const void* pointer, u8* tag, usize* requested) const;

    // nullptr restores the default handler (fatal_error).
    void set_fault_handler(FaultHandler handler, void* user);

private:
    static constexpr u8 kPageBorrowed = 1;

    struct SmallState
    {
        u16 partial[kSmallClassCount] = {};    // head page of each class's partial list
        u16 empty_page[kSmallClassCount] = {}; // one empty page each class keeps listed
        u32 pages = 0;
        u32 free_page_count = 0;
        u32 borrowed_pages = 0;
        u32 slot_bytes = 0;
        u32 metadata_bytes = 0;
    };

    // Two-level segregated fit: 16 second-level bins per power of two, exact 16-byte bins below
    // 256. Enough first levels for any block smaller than the arena cap.
    static constexpr u32 kSecondLevelShift = 4;
    static constexpr u32 kSecondLevelCount = 1u << kSecondLevelShift;
    static constexpr u32 kFirstLevelCount = static_cast<u32>(std::bit_width(kMaxArenaBytes - 1)) - 7;

    struct LargeState
    {
        u32 first_level_map = 0;
        u32 second_level_map[kFirstLevelCount] = {};
        u32 heads[kFirstLevelCount][kSecondLevelCount] = {};
        u32 begin = 0;       // offset of the first block
        u32 last = kNoBlock; // the block ending at the top
        u32 free_bytes = 0;
    };

    // Small tier (allocator_small.cpp; fast paths below)
    void* alloc_small(u32 size_class);
    usize free_small(void* pointer);
    EMBER_COLD_FN void init_small();
    u16 new_page(u32 size_class);
    SmallPage* take_free_page();
    void retire_page(SmallPage* page);
    void release_page(SmallPage* page);
    void push_partial(SmallPage* page);
    void unlink_partial(SmallPage* page);
    bool is_small(const void* pointer) const;
    SmallPage* page_at(u16 index) const;
    u16 page_index(const void* page) const;
    static const SmallPage* page_of(const void* pointer);
    static void set_bit(u32* bitmap, u32 index, bool set);

#if EMBER_ENABLE_MEM_TRACKING
    u8* shadow_of(const SmallPage* page, const void* slot) const;
    void track_small(void* slot, usize size, u8 tag);
    bool untrack_small(void* slot, u8* tag, usize* requested);
#endif // EMBER_ENABLE_MEM_TRACKING

    // Large tier (allocator_large.cpp)
    void* alloc_large(usize size, usize alignment);
    usize free_large(void* pointer);
    bool resize_large_in_place(void* pointer, usize size);
    EMBER_COLD_FN void init_large();
    EMBER_COLD_FN bool hold_first(u32 held_bytes);
    BlockHeader* block_at(u32 offset) const;
    u32 block_size(u32 offset) const;
    void insert_free(u32 offset);
    void remove_free(u32 offset);
    u32 find_free(u32 block_bytes);
    u32 extend(u32 block_bytes);
    void mark_used(u32 offset);
    void split(u32 offset, u32 block_bytes);
    void release_block(u32 offset);
    usize largest_free_block() const;

#if EMBER_ENABLE_MEM_TRACKING
    bool is_live_block(const BlockHeader* block) const;
    void check_poison(const BlockHeader* block, u32 bytes);
#endif // EMBER_ENABLE_MEM_TRACKING

    // The gap between the tiers.
    bool grow_large(u32 bytes);
    void update_peak();

    void fault(Fault fault, const void* address, u32 detail) const;

    usize m_base = 0; // page-aligned address
    u32 m_bytes = 0;
    u32 m_large_top = 0; // offsets from m_base
    u32 m_small_low = 0;
    u32 m_peak_committed = 0;
    u32 m_held_block_bytes = 0;              // the first large block, kept for the caller until release_held()
    u32 m_small_bitmap[kMaxPages / 32] = {}; // pages holding slots
    u32 m_free_bitmap[kMaxPages / 32] = {};  // released pages above the frontier
    SmallState m_small;
    LargeState m_large;
    FaultHandler m_fault_handler = nullptr;
    void* m_fault_user = nullptr;
};

// ------------------------------------------------------------------------------------------------
// Inline fast paths
// ------------------------------------------------------------------------------------------------

inline bool Allocator::is_small(const void* pointer) const
{
    const u32 index = static_cast<u32>((reinterpret_cast<usize>(pointer) - m_base) >> kPageShift);
    return ((m_small_bitmap[index >> 5] >> (index & 31u)) & 1u) != 0;
}

inline SmallPage* Allocator::page_at(u16 index) const
{
    return reinterpret_cast<SmallPage*>(m_base + (static_cast<usize>(index) << kPageShift));
}

inline u16 Allocator::page_index(const void* page) const
{
    return static_cast<u16>((reinterpret_cast<usize>(page) - m_base) >> kPageShift);
}

inline const SmallPage* Allocator::page_of(const void* pointer)
{
    return reinterpret_cast<const SmallPage*>(reinterpret_cast<usize>(pointer) & ~static_cast<usize>(kPageBytes - 1));
}

inline void* Allocator::alloc_small(u32 size_class)
{
    u16 index = m_small.partial[size_class];

    if (index == kNoPage) [[unlikely]]
    {
        index = new_page(size_class);

        if (index == kNoPage) [[unlikely]]
        {
            return nullptr;
        }
    }

    SmallPage* page = page_at(index);
    void* slot = reinterpret_cast<u8*>(page) + page->free_head;
    page->free_head = *static_cast<const u16*>(slot);

    if (page->used++ == 0)
    {
        // The only empty page on a class's list is the one it keeps.
        m_small.empty_page[size_class] = kNoPage;
    }

    if (page->free_head == 0) [[unlikely]]
    {
        // Full: it is the list's head, so it leaves the list from the front.
        m_small.partial[size_class] = page->next;

        if (page->next != kNoPage)
        {
            page_at(page->next)->prev = kNoPage;
        }
    }

    return slot;
}

inline usize Allocator::free_small(void* pointer)
{
    const usize address = reinterpret_cast<usize>(pointer);
    SmallPage* page = reinterpret_cast<SmallPage*>(address & ~static_cast<usize>(kPageBytes - 1));
    const u32 size_class = page->size_class;

    *static_cast<u16*>(pointer) = page->free_head;
    page->free_head = static_cast<u16>(address & (kPageBytes - 1));

    if (page->used == kSmallClasses.capacity[size_class]) [[unlikely]]
    {
        push_partial(page);
    }

    if (--page->used == 0) [[unlikely]]
    {
        retire_page(page);
    }

    return kSmallClasses.bytes[size_class];
}

inline void* Allocator::alloc(usize size, usize alignment, u8 tag, usize* backing)
{
    EMBER_ASSERT_MSG(m_base != 0, "heap used before initialization");
    EMBER_ASSERT_MSG(alignment >= 4 && (alignment & (alignment - 1)) == 0,
                     "heap alignment must be a power of two from 4");

    const u32 size_class = small_class_for(size, alignment);

    if (size_class < kSmallClassCount) [[likely]]
    {
        void* slot = alloc_small(size_class);
        *backing = slot != nullptr ? kSmallClasses.bytes[size_class] : 0;

#if EMBER_ENABLE_MEM_TRACKING
        if (slot != nullptr)
        {
            track_small(slot, size, tag);
        }
#else  // EMBER_ENABLE_MEM_TRACKING
        static_cast<void>(tag);
#endif // EMBER_ENABLE_MEM_TRACKING

        return slot;
    }

    void* payload = alloc_large(size, alignment);

    if (payload == nullptr) [[unlikely]]
    {
        *backing = 0;
        return nullptr;
    }

    BlockHeader* block = static_cast<BlockHeader*>(static_cast<void*>(static_cast<u8*>(payload) - kBlockHeaderBytes));
    *backing = block->size_flags & ~(kGranule - 1);

#if EMBER_ENABLE_MEM_TRACKING
    block->requested = static_cast<u32>(size);
    block->tag = tag;
#endif // EMBER_ENABLE_MEM_TRACKING

    return payload;
}

inline Released Allocator::free(void* pointer)
{
    Released released{ 0, 0, 0, true };

#if EMBER_ENABLE_MEM_TRACKING
    if (!owns(pointer)) [[unlikely]]
    {
        fault(Fault::NotInArena, pointer, 0);
        released.ok = false;
        return released;
    }

    if (is_small(pointer))
    {
        if (!untrack_small(pointer, &released.tag, &released.requested)) [[unlikely]]
        {
            released.ok = false;
            return released;
        }

        released.backing = free_small(pointer);
    }
    else
    {
        if (!tracking(pointer, &released.tag, &released.requested)) [[unlikely]]
        {
            released.ok = false;
            return released;
        }

        released.backing = free_large(pointer);
    }
#else  // EMBER_ENABLE_MEM_TRACKING
    EMBER_ASSERT_MSG(owns(pointer), "heap free of a pointer outside the arena");
    released.backing = is_small(pointer) ? free_small(pointer) : free_large(pointer);
    released.requested = released.backing;
#endif // EMBER_ENABLE_MEM_TRACKING

    return released;
}

} // namespace ember::mem
