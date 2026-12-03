// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: allocator_tests.cpp
// Brief: mem::Allocator on its own arena (a block from the process heap): size classes,
//        alignment, the tier boundary, page release, TLSF coalescing, the held block, realloc,
//        exhaustion and recovery, a randomized run against a reference model, and (tracking
//        builds) the fault checks through a recording fault handler.
// ================================================================================================

#include "ember/engine/mem/allocator.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;
using namespace ember::mem;

namespace
{

constexpr usize kTestArenaBytes = 4u * 1024u * 1024u;

struct FaultLog
{
    u32 count = 0;
    Fault last = Fault::NotInArena;
    const void* address = nullptr;
};

void record_fault(void* user, Fault fault, const void* address, u32 /*detail*/)
{
    FaultLog* log = static_cast<FaultLog*>(user);
    ++log->count;
    log->last = fault;
    log->address = address;
}

// An Allocator over its own arena, both from the process heap (Tag::Tests), with a fault handler
// that records instead of stopping.
class TestHeap final
{
public:
    explicit TestHeap(usize arena_bytes = kTestArenaBytes, usize held_bytes = 0)
    {
        m_allocator = create<Allocator>(Tag::Tests);
        m_memory = mem::alloc(arena_bytes + kPageBytes, Tag::Tests, Alignment::Align128);

        // Page-align the start so a held range can begin on it.
        u8* const begin = align_up(static_cast<u8*>(m_memory));
        m_begin = begin;
        m_ok = m_allocator->init(begin, begin + arena_bytes, held_bytes);
        m_allocator->set_fault_handler(&record_fault, &faults);
    }

    ~TestHeap()
    {
        destroy(m_allocator);
        mem::free(m_memory);
    }

    TestHeap(const TestHeap&) = delete;
    TestHeap& operator=(const TestHeap&) = delete;

    static u8* align_up(u8* pointer)
    {
        return reinterpret_cast<u8*>((reinterpret_cast<usize>(pointer) + kPageBytes - 1) &
                                     ~static_cast<usize>(kPageBytes - 1));
    }

    bool ok() const { return m_ok; }
    Allocator& allocator() { return *m_allocator; }
    u8* begin() const { return m_begin; }

    void* alloc_bytes(usize size, usize alignment = 8, u8 tag = 1)
    {
        usize backing = 0;
        return m_allocator->alloc(size, alignment, tag, &backing);
    }

    FaultLog faults;

private:
    Allocator* m_allocator = nullptr;
    void* m_memory = nullptr;
    u8* m_begin = nullptr;
    bool m_ok = false;
};

bool is_aligned(const void* pointer, usize alignment)
{
    return (reinterpret_cast<usize>(pointer) & (alignment - 1)) == 0;
}

// Deterministic xorshift32.
class Random final
{
public:
    explicit Random(u32 seed)
        : m_state{ seed }
    {
    }

    u32 next()
    {
        m_state ^= m_state << 13;
        m_state ^= m_state >> 17;
        m_state ^= m_state << 5;
        return m_state;
    }

    u32 below(u32 bound) { return next() % bound; }

private:
    u32 m_state;
};

// Fills a block with a pattern derived from its id and checks it back: overlapping blocks or a
// wrong copy show up as a mismatch.
void fill(void* memory, usize bytes, u32 id)
{
    u8* const data = static_cast<u8*>(memory);

    for (usize i = 0; i < bytes; ++i)
    {
        data[i] = static_cast<u8>(id * 31u + i);
    }
}

bool verify(const void* memory, usize bytes, u32 id)
{
    const u8* const data = static_cast<const u8*>(memory);

    for (usize i = 0; i < bytes; ++i)
    {
        if (data[i] != static_cast<u8>(id * 31u + i))
        {
            return false;
        }
    }

    return true;
}

// Allocates `size` blocks until the arena is full and returns how many fit; frees them after.
u32 fill_until_full(TestHeap& heap, usize size, void** blocks, u32 capacity)
{
    u32 count = 0;

    while (count < capacity)
    {
        void* block = heap.alloc_bytes(size);

        if (block == nullptr)
        {
            break;
        }

        blocks[count++] = block;
    }

    for (u32 i = 0; i < count; ++i)
    {
        heap.allocator().free(blocks[i]);
    }

    return count;
}

} // namespace

EMBER_TEST(Allocator, ClassTableIsTightest)
{
    for (u32 level = 0; level < 3; ++level)
    {
        const usize alignment = 4u << level;

        for (usize size = 0; size <= kSmallMaxBytes; ++size)
        {
            const u32 size_class = small_class_for(size, alignment);
            EMBER_REQUIRE(size_class < kSmallClassCount);

            // Big enough and aligned enough...
            EMBER_CHECK(kSmallClasses.bytes[size_class] >= size);
            EMBER_CHECK(kSmallClasses.alignment[size_class] >= alignment);

            // ...and no smaller class would do.
            for (u32 smaller = 0; smaller < size_class; ++smaller)
            {
                EMBER_CHECK(kSmallClasses.bytes[smaller] < size || kSmallClasses.alignment[smaller] < alignment);
            }
        }
    }

    EMBER_CHECK_EQ(small_class_for(kSmallMaxBytes + 1, 8), kSmallClassCount);
    EMBER_CHECK_EQ(small_class_for(8, 32), kSmallClassCount);
}

EMBER_TEST(Allocator, InitRefusesBadRanges)
{
    TestHeap heap;
    EMBER_REQUIRE(heap.ok());

    Allocator& allocator = heap.allocator();
    EMBER_CHECK(!allocator.init(heap.begin(), heap.begin() + kTestArenaBytes)); // Already initialized.

    Allocator* fresh = create<Allocator>(Tag::Tests);
    EMBER_CHECK(!fresh->init(heap.begin(), heap.begin() + 2 * kPageBytes));                      // Too small.
    EMBER_CHECK(!fresh->init(heap.begin() + 8, heap.begin() + kTestArenaBytes, 3 * kPageBytes)); // Held, unaligned.
    EMBER_CHECK(!fresh->init(heap.begin(), heap.begin() + kTestArenaBytes, kGranule));           // Held, too small.
    EMBER_CHECK(!fresh->init(heap.begin(), heap.begin() + kTestArenaBytes, kTestArenaBytes));    // Held, too big.
    EMBER_CHECK(!fresh->is_initialized());
    destroy(fresh);
}

EMBER_TEST(Allocator, SmallClassesAlignedAndDistinct)
{
    TestHeap heap;
    EMBER_REQUIRE(heap.ok());

    constexpr u32 kPerClass = 40;
    void* blocks[kPerClass];

    for (u32 size_class = 0; size_class < kSmallClassCount; ++size_class)
    {
        const usize size = kSmallClasses.bytes[size_class];
        const usize alignment = kSmallClasses.alignment[size_class];

        for (u32 i = 0; i < kPerClass; ++i)
        {
            usize backing = 0;
            blocks[i] = heap.allocator().alloc(size, alignment, 1, &backing);
            EMBER_REQUIRE(blocks[i] != nullptr);
            EMBER_CHECK(is_aligned(blocks[i], alignment));
            EMBER_CHECK_EQ(backing, size);
            EMBER_CHECK_EQ(heap.allocator().usable_size(blocks[i]), size);
            fill(blocks[i], size, i);
        }

        for (u32 i = 0; i < kPerClass; ++i)
        {
            EMBER_CHECK(verify(blocks[i], size, i));
            EMBER_CHECK(heap.allocator().free(blocks[i]).backing == size);
        }
    }

    EMBER_CHECK_EQ(heap.faults.count, 0u);
}

EMBER_TEST(Allocator, LargeAlignments)
{
    TestHeap heap;
    EMBER_REQUIRE(heap.ok());

    const usize alignments[] = { 4, 8, 16, 32, 64, 128, 4096 };
    const usize sizes[] = { 8, 100, 257, 1000, 4096, 70000 };

    for (const usize alignment : alignments)
    {
        for (const usize size : sizes)
        {
            void* block = heap.alloc_bytes(size, alignment);
            EMBER_REQUIRE(block != nullptr);
            EMBER_CHECK(is_aligned(block, alignment));
            EMBER_CHECK(heap.allocator().usable_size(block) >= size);
            fill(block, size, static_cast<u32>(size));
            EMBER_CHECK(verify(block, size, static_cast<u32>(size)));
            heap.allocator().free(block);
        }
    }

    EMBER_CHECK_EQ(heap.faults.count, 0u);
}

EMBER_TEST(Allocator, TierBoundary)
{
    TestHeap heap;
    EMBER_REQUIRE(heap.ok());

    void* small = heap.alloc_bytes(kSmallMaxBytes, 16);
    void* large = heap.alloc_bytes(kSmallMaxBytes + 1, 16);
    void* over_aligned = heap.alloc_bytes(8, 32);

    EMBER_REQUIRE(small != nullptr && large != nullptr && over_aligned != nullptr);
    EMBER_CHECK_EQ(heap.allocator().usable_size(small), kSmallMaxBytes);
    EMBER_CHECK(heap.allocator().usable_size(large) >= kSmallMaxBytes + 1);
    EMBER_CHECK_EQ((heap.allocator().usable_size(large) + kBlockHeaderBytes) % kGranule, 0u);
    EMBER_CHECK(is_aligned(over_aligned, 32));

    const TierStats stats = heap.allocator().tier_stats();
    EMBER_CHECK(stats.small_pages >= 1);
    EMBER_CHECK(stats.large_bytes > 0);

    heap.allocator().free(small);
    heap.allocator().free(large);
    heap.allocator().free(over_aligned);
}

EMBER_TEST(Allocator, LargeBlocksCoalesce)
{
    TestHeap heap;
    EMBER_REQUIRE(heap.ok());

    // Three neighbours and a guard, so the freed run is not on top (where it would join the gap).
    void* a = heap.alloc_bytes(1024);
    void* b = heap.alloc_bytes(1024);
    void* c = heap.alloc_bytes(1024);
    void* guard = heap.alloc_bytes(1024);
    EMBER_REQUIRE(a != nullptr && b != nullptr && c != nullptr && guard != nullptr);
    EMBER_CHECK(static_cast<u8*>(b) > static_cast<u8*>(a) && static_cast<u8*>(c) > static_cast<u8*>(b));

    heap.allocator().free(a);
    heap.allocator().free(c);
    heap.allocator().free(b); // Merges with both neighbours.

    // Only a merged block can serve 2 KiB from where `a` was.
    void* merged = heap.alloc_bytes(2048);
    EMBER_CHECK(merged == a);

    heap.allocator().free(merged);
    heap.allocator().free(guard);

    // Everything back in the gap: the large tier is empty.
    EMBER_CHECK_EQ(heap.allocator().tier_stats().large_bytes, 0u);
    EMBER_CHECK_EQ(heap.faults.count, 0u);
}

EMBER_TEST(Allocator, PagesReturnToTheGap)
{
    TestHeap heap;
    EMBER_REQUIRE(heap.ok());

    const usize gap_before = heap.allocator().tier_stats().gap_bytes;

    // Several pages' worth of 64-byte slots.
    constexpr u32 kBlocks = 400;
    void* blocks[kBlocks];

    for (u32 i = 0; i < kBlocks; ++i)
    {
        blocks[i] = heap.alloc_bytes(64);
        EMBER_REQUIRE(blocks[i] != nullptr);
    }

    EMBER_CHECK(heap.allocator().tier_stats().small_pages >= 6);

    for (u32 i = 0; i < kBlocks; ++i)
    {
        heap.allocator().free(blocks[i]);
    }

    // The class keeps one empty page; the rest went back to the gap.
    const TierStats after = heap.allocator().tier_stats();
    EMBER_CHECK_EQ(after.small_pages, 1u);
    EMBER_CHECK_EQ(after.small_free_pages, 0u);
    EMBER_CHECK(after.gap_bytes >= gap_before - 2 * kPageBytes);
}

EMBER_TEST(Allocator, ExhaustionAndRecovery)
{
    TestHeap heap{ 1024u * 1024u };
    EMBER_REQUIRE(heap.ok());

    constexpr u32 kCapacity = 20000;
    void** blocks = static_cast<void**>(mem::alloc(sizeof(void*) * kCapacity, Tag::Tests));

    // Fill with large blocks, then small ones, then large again: each tier gives everything back.
    const u32 large_first = fill_until_full(heap, 16 * 1024, blocks, kCapacity);
    const u32 small = fill_until_full(heap, 48, blocks, kCapacity);
    const u32 large_again = fill_until_full(heap, 16 * 1024, blocks, kCapacity);

    EMBER_CHECK(large_first >= 50);
    EMBER_CHECK(small >= 10000);
    EMBER_CHECK_EQ(large_again, large_first);

    // A single block of nearly the whole arena fits once everything is free.
    void* huge = heap.alloc_bytes(900u * 1024u);
    EMBER_CHECK(huge != nullptr);
    heap.allocator().free(huge);

    mem::free(blocks);
    EMBER_CHECK_EQ(heap.faults.count, 0u);
}

EMBER_TEST(Allocator, HeldBlockStaysIntact)
{
    // The held range is written before init, as the ELF loader writes .bootdata.
    constexpr usize kHeld = 3 * kPageBytes + 100;
    u8* const memory = static_cast<u8*>(mem::alloc(kTestArenaBytes + kPageBytes, Tag::Tests, Alignment::Align128));
    u8* const begin = TestHeap::align_up(memory);

    for (usize i = 0; i < kHeld; ++i)
    {
        begin[i] = static_cast<u8>(i * 7u);
    }

    Allocator* allocator = create<Allocator>(Tag::Tests);
    EMBER_REQUIRE(allocator->init(begin, begin + kTestArenaBytes, kHeld));

    // Fill the heap a little: none of it may land on the held bytes past the 16-byte header.
    void* blocks[64];
    for (u32 i = 0; i < 64; ++i)
    {
        usize backing = 0;
        blocks[i] = allocator->alloc(i % 2 == 0 ? 40 : 3000, 8, 1, &backing);
        EMBER_REQUIRE(blocks[i] != nullptr);
        EMBER_CHECK(static_cast<u8*>(blocks[i]) >= begin + kHeld);
        fill(blocks[i], i % 2 == 0 ? 40 : 3000, i);
    }

    bool intact = true;
    for (usize i = kGranule; i < kHeld; ++i)
    {
        intact = intact && begin[i] == static_cast<u8>(i * 7u);
    }
    EMBER_CHECK(intact);

    for (void* block : blocks)
    {
        allocator->free(block);
    }

    // Released, the held bytes serve allocations again; a second release has nothing left.
    // The block starts at most one granule in (its header sits in the spare bytes) and covers the rest.
    EMBER_CHECK(allocator->release_held() >= kHeld - kGranule);
    EMBER_CHECK_EQ(allocator->release_held(), 0u);

    usize backing = 0;
    void* first = allocator->alloc(2 * kPageBytes, 8, 1, &backing);
    EMBER_CHECK(static_cast<u8*>(first) < begin + kHeld);
    allocator->free(first);

    destroy(allocator);
    mem::free(memory);
}

EMBER_TEST(Allocator, Realloc)
{
    TestHeap heap;
    EMBER_REQUIRE(heap.ok());
    Allocator& allocator = heap.allocator();
    usize old_backing = 0;
    usize new_backing = 0;

    // Small, same class: stays.
    void* small = heap.alloc_bytes(20);
    fill(small, 20, 1);
    EMBER_CHECK(allocator.realloc(small, 19, 8, 1, &old_backing, &new_backing) == small);

    // Small to a bigger class: moves and keeps the data.
    void* grown = allocator.realloc(small, 200, 8, 1, &old_backing, &new_backing);
    EMBER_REQUIRE(grown != nullptr);
    EMBER_CHECK(verify(grown, 19, 1));
    EMBER_CHECK_EQ(new_backing, 200u);

    // Large on top: grows in place into the gap.
    void* large = heap.alloc_bytes(4000);
    fill(large, 4000, 2);
    EMBER_CHECK(allocator.realloc(large, 9000, 8, 1, &old_backing, &new_backing) == large);
    EMBER_CHECK(verify(large, 4000, 2));
    EMBER_CHECK(new_backing > old_backing);

    // Shrinks in place.
    EMBER_CHECK(allocator.realloc(large, 1000, 8, 1, &old_backing, &new_backing) == large);
    EMBER_CHECK(verify(large, 1000, 2));
    EMBER_CHECK(new_backing < old_backing);

    // Below another block: grows into a free neighbour.
    void* neighbour = heap.alloc_bytes(8000);
    void* guard = heap.alloc_bytes(1000);
    allocator.free(neighbour);
    EMBER_CHECK(allocator.realloc(large, 6000, 8, 1, &old_backing, &new_backing) == large);
    EMBER_CHECK(verify(large, 1000, 2));

    allocator.free(grown);
    allocator.free(large);
    allocator.free(guard);
    EMBER_CHECK_EQ(heap.faults.count, 0u);
}

EMBER_TEST(Allocator, RandomAgainstModel)
{
    TestHeap heap;
    EMBER_REQUIRE(heap.ok());

    struct Live
    {
        void* pointer;
        usize size;
        u32 id;
    };

    constexpr u32 kSlots = 512;
    constexpr u32 kOperations = 12000;
    Live* live = static_cast<Live*>(mem::alloc(sizeof(Live) * kSlots, Tag::Tests));
    std::memset(static_cast<void*>(live), 0, sizeof(Live) * kSlots);

    const usize alignments[] = { 4, 8, 16, 16, 64, 128 };
    Random random{ 0x1234567u };
    u32 next_id = 1;
    u32 failures = 0;

    for (u32 op = 0; op < kOperations; ++op)
    {
        Live& slot = live[random.below(kSlots)];

        if (slot.pointer != nullptr)
        {
            failures += verify(slot.pointer, slot.size, slot.id) ? 0u : 1u;
            heap.allocator().free(slot.pointer);
            slot.pointer = nullptr;
            continue;
        }

        const u32 kind = random.below(100);
        const usize size = kind < 75   ? random.below(257)
                           : kind < 97 ? 257 + random.below(16 * 1024)
                                       : 16 * 1024 + random.below(96 * 1024);
        const usize alignment = alignments[random.below(6)];

        void* pointer = heap.alloc_bytes(size, alignment);

        if (pointer == nullptr)
        {
            continue; // Full for this size: the model just skips it.
        }

        failures += is_aligned(pointer, alignment) ? 0u : 1u;
        failures += heap.allocator().usable_size(pointer) >= size ? 0u : 1u;

        slot = Live{ pointer, size, next_id++ };
        fill(pointer, size, slot.id);
    }

    for (u32 i = 0; i < kSlots; ++i)
    {
        if (live[i].pointer != nullptr)
        {
            failures += verify(live[i].pointer, live[i].size, live[i].id) ? 0u : 1u;
            heap.allocator().free(live[i].pointer);
        }
    }

    EMBER_CHECK_EQ(failures, 0u);
    EMBER_CHECK_EQ(heap.faults.count, 0u);
    EMBER_CHECK(heap.allocator().tier_stats().small_pages <= kSmallClassCount); // One kept empty page per class.

    mem::free(live);
}

#if EMBER_ENABLE_MEM_TRACKING

EMBER_TEST(AllocatorFaults, DoubleFreeSmall)
{
    TestHeap heap;
    EMBER_REQUIRE(heap.ok());

    void* slot = heap.alloc_bytes(32);
    EMBER_CHECK(heap.allocator().free(slot).ok);
    EMBER_CHECK(!heap.allocator().free(slot).ok);
    EMBER_CHECK_EQ(heap.faults.count, 1u);
    EMBER_CHECK(heap.faults.last == Fault::DoubleFree);
}

EMBER_TEST(AllocatorFaults, DoubleFreeLarge)
{
    TestHeap heap;
    EMBER_REQUIRE(heap.ok());

    void* block = heap.alloc_bytes(1024);
    void* guard = heap.alloc_bytes(1024);
    EMBER_CHECK(heap.allocator().free(block).ok);
    EMBER_CHECK(!heap.allocator().free(block).ok);
    EMBER_CHECK_EQ(heap.faults.count, 1u);
    EMBER_CHECK(heap.faults.last == Fault::DoubleFree);
    heap.allocator().free(guard);
}

EMBER_TEST(AllocatorFaults, WriteAfterFreeSmall)
{
    TestHeap heap;
    EMBER_REQUIRE(heap.ok());

    u32* slot = static_cast<u32*>(heap.alloc_bytes(32));
    EMBER_REQUIRE(slot != nullptr);
    heap.allocator().free(slot);
    slot[3] = 0x12345678u; // A stale pointer writes into the free slot.

    // The free list is LIFO: the next allocation of the class is that slot, and its poison is checked.
    void* again = heap.alloc_bytes(32);
    EMBER_CHECK(again == slot);
    EMBER_CHECK_EQ(heap.faults.count, 1u);
    EMBER_CHECK(heap.faults.last == Fault::WriteAfterFree);
    heap.allocator().free(again);
}

EMBER_TEST(AllocatorFaults, WriteAfterFreeLarge)
{
    TestHeap heap;
    EMBER_REQUIRE(heap.ok());

    u32* block = static_cast<u32*>(heap.alloc_bytes(2048));
    EMBER_REQUIRE(block != nullptr);
    void* guard = heap.alloc_bytes(1024); // Keeps the freed block out of the gap.
    heap.allocator().free(block);
    block[0] = 0x12345678u;

    void* again = heap.alloc_bytes(1024);
    EMBER_CHECK(again == block);
    EMBER_CHECK_EQ(heap.faults.count, 1u);
    EMBER_CHECK(heap.faults.last == Fault::WriteAfterFree);
    heap.allocator().free(again);
    heap.allocator().free(guard);
}

EMBER_TEST(AllocatorFaults, ForeignAndMisalignedFree)
{
    TestHeap heap;
    EMBER_REQUIRE(heap.ok());

    u32 outside = 0;
    EMBER_CHECK(!heap.allocator().free(&outside).ok);
    EMBER_CHECK(heap.faults.last == Fault::NotInArena);

    u8* slot = static_cast<u8*>(heap.alloc_bytes(32));
    EMBER_CHECK(!heap.allocator().free(slot + 4).ok);
    EMBER_CHECK(heap.faults.last == Fault::NotASlot);
    EMBER_CHECK_EQ(heap.faults.count, 2u);
    heap.allocator().free(slot);
}

EMBER_TEST(AllocatorFaults, TrackingRecordsTagAndSize)
{
    TestHeap heap;
    EMBER_REQUIRE(heap.ok());

    void* small = heap.alloc_bytes(37, 8, 7);
    void* large = heap.alloc_bytes(1000, 8, 9);
    u8 tag = 0;
    usize requested = 0;

    EMBER_CHECK(heap.allocator().tracking(small, &tag, &requested));
    EMBER_CHECK_EQ(tag, 7u);
    EMBER_CHECK_EQ(requested, 37u);

    EMBER_CHECK(heap.allocator().tracking(large, &tag, &requested));
    EMBER_CHECK_EQ(tag, 9u);
    EMBER_CHECK_EQ(requested, 1000u);

    const Released released = heap.allocator().free(small);
    EMBER_CHECK_EQ(released.tag, 7u);
    EMBER_CHECK_EQ(released.requested, 37u);
    EMBER_CHECK_EQ(released.backing, 40u);
    heap.allocator().free(large);
}

#endif // EMBER_ENABLE_MEM_TRACKING
