// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: heap_tests.cpp
// Brief: The process heap: tags and ledgers, every Alignment, failure paths, create/destroy and
//        UniquePtr, LinearArena, DeferredObject, the M1 gate's stress test (every ledger back to
//        baseline), and on PS2 the C library's ledger, untagged operator new, the boot data and
//        the stack paint.
// ================================================================================================

#include "ember/engine/hash.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/allocator.hpp"
#include "ember/engine/mem/deferred_object.hpp"
#include "ember/engine/mem/linear_arena.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/test/test.hpp"

#if EMBER_PLATFORM_PS2

    #include <cstdlib>
#endif // EMBER_PLATFORM_PS2

#include <cstring>

using namespace ember;

namespace
{

bool is_aligned(const void* pointer, usize alignment)
{
    return (reinterpret_cast<usize>(pointer) & (alignment - 1)) == 0;
}

struct Counted
{
    static inline u32 s_constructed = 0;
    static inline u32 s_destroyed = 0;

    explicit Counted(u32 init)
        : value{ init }
    {
        ++s_constructed;
    }
    ~Counted() { ++s_destroyed; }

    u32 value;
};

struct alignas(64) DmaBlock
{
    u8 bytes[64];
};

class Random final
{
public:
    explicit Random(u32 seed)
        : m_state{ seed }
    {
    }

    u32 below(u32 bound)
    {
        m_state ^= m_state << 13;
        m_state ^= m_state >> 17;
        m_state ^= m_state << 5;
        return m_state % bound;
    }

private:
    u32 m_state;
};

} // namespace

EMBER_TEST(Heap, MainEntered)
{
    EMBER_CHECK(mem::main_entered());
}

EMBER_TEST(Heap, LedgersFollowAllocations)
{
    const mem::Stats total_before = mem::total_stats();
    const mem::Stats tag_before = mem::tag_stats(mem::Tag::Tests);

    void* block = mem::alloc(100, mem::Tag::Tests);
    EMBER_REQUIRE(block != nullptr);

    const mem::Stats total_live = mem::total_stats();
    EMBER_CHECK_EQ(total_live.count, total_before.count + 1);
    EMBER_CHECK(total_live.backing_bytes >= total_before.backing_bytes + 100);

#if EMBER_ENABLE_MEM_TRACKING
    const mem::Stats tag_live = mem::tag_stats(mem::Tag::Tests);
    EMBER_CHECK_EQ(tag_live.count, tag_before.count + 1);
    EMBER_CHECK_EQ(tag_live.requested_bytes, tag_before.requested_bytes + 100);
    EMBER_CHECK(tag_live.peak_requested_bytes >= tag_live.requested_bytes);
#else  // EMBER_ENABLE_MEM_TRACKING
    EMBER_CHECK_EQ(mem::tag_stats(mem::Tag::Tests).count, 0u);
#endif // EMBER_ENABLE_MEM_TRACKING

    mem::free(block);
    EMBER_CHECK_EQ(mem::total_stats().count, total_before.count);
    EMBER_CHECK_EQ(mem::tag_stats(mem::Tag::Tests).count, tag_before.count);
}

EMBER_TEST(Heap, ResetPeaks)
{
    void* block = mem::alloc(4096, mem::Tag::Tests);
    EMBER_REQUIRE(block != nullptr);
    mem::free(block);

    // The block is gone but the peaks remember it, until reset_peaks() brings them down to now.
    const mem::Stats total = mem::total_stats();
    EMBER_CHECK(total.peak_backing_bytes >= total.backing_bytes + 4096);
#if EMBER_ENABLE_MEM_TRACKING
    const mem::Stats tag = mem::tag_stats(mem::Tag::Tests);
    EMBER_CHECK(tag.peak_requested_bytes >= tag.requested_bytes + 4096);
#endif // EMBER_ENABLE_MEM_TRACKING

    mem::reset_peaks();

    const mem::Stats reset = mem::total_stats();
    EMBER_CHECK_EQ(reset.peak_backing_bytes, reset.backing_bytes);
    EMBER_CHECK_EQ(reset.peak_requested_bytes, reset.requested_bytes);
#if EMBER_ENABLE_MEM_TRACKING
    const mem::Stats reset_tag = mem::tag_stats(mem::Tag::Tests);
    EMBER_CHECK_EQ(reset_tag.peak_backing_bytes, reset_tag.backing_bytes);
    EMBER_CHECK_EQ(reset_tag.peak_requested_bytes, reset_tag.requested_bytes);
#endif // EMBER_ENABLE_MEM_TRACKING
}

EMBER_TEST(Heap, LedgersEqualNamesTheChangedTag)
{
    const mem::LedgerSnapshot before = mem::ledger_snapshot();
    mem::Tag changed = mem::Tag::Core;
    EMBER_CHECK(mem::ledgers_equal(before, before, &changed));

    // A tag and the total: the tag is named.
    mem::LedgerSnapshot after = before;
    after.total.count += 1;
    after.tags[static_cast<u32>(mem::Tag::Audio)].count += 1;
    EMBER_CHECK(!mem::ledgers_equal(before, after, &changed));
    EMBER_CHECK(changed == mem::Tag::Audio);

    // Only the total, as in builds without tracking.
    after = before;
    after.total.requested_bytes += 8;
    EMBER_CHECK(!mem::ledgers_equal(before, after, &changed));
    EMBER_CHECK(changed == mem::kInvalidTag);

    // Peaks are not part of a snapshot's comparison.
    after = before;
    after.total.peak_backing_bytes += 64;
    EMBER_CHECK(mem::ledgers_equal(before, after, &changed));
}

EMBER_TEST(Heap, TagNames)
{
    // Every tag has its own name: a missing case would print "?" (or a neighbour's name).
    for (u32 i = 0; i < mem::kTagCount; ++i)
    {
        const char* name = mem::tag_name(static_cast<mem::Tag>(i));
        EMBER_REQUIRE(name != nullptr);
        EMBER_CHECK(std::strcmp(name, "?") != 0);

        for (u32 j = 0; j < i; ++j)
        {
            EMBER_CHECK(std::strcmp(name, mem::tag_name(static_cast<mem::Tag>(j))) != 0);
        }
    }
    EMBER_CHECK(std::strcmp(mem::tag_name(mem::Tag::Tests), "Tests") == 0);
}

EMBER_TEST(Heap, LogLedgers)
{
    // Counts the mem channel's lines and keeps the first.
    class Sink final : public log::Sink
    {
    public:
        void write(log::Level, log::Channel channel, const char* line) override
        {
            if (channel == log::Channel::Mem && count++ == 0)
            {
                std::strncpy(first, line, sizeof(first) - 1);
            }
        }

        char first[log::kMaxLineLength] = {};
        u32 count = 0;
    };

    Sink sink;
    EMBER_REQUIRE(log::add_sink(&sink));
    void* block = mem::alloc(32, mem::Tag::Tests); // at least one live tag to list
    mem::log_ledgers("ledgers");
    mem::free(block);
    log::remove_sink(&sink);

#if EMBER_ENABLE_LOG
    EMBER_CHECK(std::strstr(sink.first, "mem: ledgers: total requested=") != nullptr);
    #if EMBER_ENABLE_MEM_TRACKING
    EMBER_CHECK(sink.count >= 2); // the total, then each live tag
    #else                         // EMBER_ENABLE_MEM_TRACKING
    EMBER_CHECK_EQ(sink.count, 1u);
    #endif                        // EMBER_ENABLE_MEM_TRACKING
#else                             // EMBER_ENABLE_LOG
    EMBER_CHECK_EQ(sink.count, 0u);
#endif                            // EMBER_ENABLE_LOG
}

EMBER_TEST(Heap, EveryAlignment)
{
    const mem::Alignment alignments[] = { mem::Alignment::Align8, mem::Alignment::Align16, mem::Alignment::Align64,
                                          mem::Alignment::Align128 };
    const usize sizes[] = { 0, 1, 24, 200, 300, 5000, 70000 };

    for (const mem::Alignment alignment : alignments)
    {
        for (const usize size : sizes)
        {
            void* block = mem::alloc(size, mem::Tag::Tests, alignment);
            EMBER_REQUIRE(block != nullptr);
            EMBER_CHECK(is_aligned(block, mem::alignment_bytes(alignment)));
            std::memset(block, 0x5A, size);
            mem::free(block);
        }
    }
}

EMBER_TEST(Heap, ZeroBytesAreUnique)
{
    void* a = mem::alloc(0, mem::Tag::Tests);
    void* b = mem::alloc(0, mem::Tag::Tests);
    EMBER_CHECK(a != nullptr && b != nullptr && a != b);
    mem::free(a);
    mem::free(b);
    mem::free(nullptr); // A no-op.
}

EMBER_TEST(Heap, TryAllocFailsCleanly)
{
    const mem::Stats before = mem::total_stats();
    EMBER_CHECK(mem::try_alloc(static_cast<usize>(mem::kMaxArenaBytes) + 1, mem::Tag::Tests) == nullptr);
    EMBER_CHECK_EQ(mem::total_stats().count, before.count);
}

EMBER_TEST(Heap, CreateDestroyUniquePtr)
{
    Counted::s_constructed = 0;
    Counted::s_destroyed = 0;

    Counted* counted = mem::create<Counted>(mem::Tag::Tests, 42u);
    EMBER_REQUIRE(counted != nullptr);
    EMBER_CHECK_EQ(counted->value, 42u);
    EMBER_CHECK_EQ(Counted::s_constructed, 1u);
    mem::destroy(counted);
    EMBER_CHECK_EQ(Counted::s_destroyed, 1u);
    mem::destroy<Counted>(nullptr);

    {
        mem::UniquePtr<Counted> owned = mem::make_unique<Counted>(mem::Tag::Tests, 7u);
        EMBER_CHECK_EQ(owned->value, 7u);
    }
    EMBER_CHECK_EQ(Counted::s_destroyed, 2u);

    DmaBlock* block = mem::create<DmaBlock>(mem::Tag::Tests);
    EMBER_CHECK(is_aligned(block, 64));
    mem::destroy(block);
}

EMBER_TEST(Heap, UniqueArrays)
{
    // A buffer of trivial elements, aligned as asked and freed by the pointer's end.
    const mem::Stats before = mem::total_stats();
    {
        mem::UniquePtr<u8[]> staging = mem::make_unique<u8[]>(mem::Tag::Tests, 4096, mem::Alignment::Align64);
        EMBER_REQUIRE(staging != nullptr);
        EMBER_CHECK(is_aligned(staging.get(), 64));
        staging[0] = 1;
        staging[4095] = 2;
        EMBER_CHECK_EQ(staging[0] + staging[4095], 3);

        mem::UniquePtr<u32[]> words = mem::make_unique<u32[]>(mem::Tag::Tests, 10); // aligned for u32
        EMBER_CHECK(is_aligned(words.get(), alignof(u32)));
        EMBER_CHECK_EQ(mem::total_stats().count, before.count + 2);

        mem::UniquePtr<u32[]> moved = std::move(words);
        EMBER_CHECK(words == nullptr && moved != nullptr);
        moved.reset();
        EMBER_CHECK_EQ(mem::total_stats().count, before.count + 1);
    }
    EMBER_CHECK_EQ(mem::total_stats().count, before.count);
}

EMBER_TEST(Heap, LinearArena)
{
    mem::LinearArena arena;
    EMBER_REQUIRE(arena.init(1024, mem::Tag::Tests));
    EMBER_CHECK_EQ(arena.capacity(), 1024u);

    void* a = arena.alloc(10);
    void* b = arena.alloc(16, mem::Alignment::Align64);
    u32* words = arena.alloc_array<u32>(4);

    EMBER_REQUIRE(a != nullptr && b != nullptr && words != nullptr);
    EMBER_CHECK(is_aligned(a, 128)); // The first allocation sits at the block's 128-aligned start.
    EMBER_CHECK(is_aligned(b, 64));
    EMBER_CHECK(static_cast<u8*>(b) >= static_cast<u8*>(a) + 10);
    EMBER_CHECK(arena.alloc(2000) == nullptr); // Full: no allocation, nothing moved.
    EMBER_CHECK(arena.used() <= 128);

    const usize peak = arena.used();
    arena.reset();
    EMBER_CHECK_EQ(arena.used(), 0u);
    EMBER_CHECK_EQ(arena.peak(), peak);
    EMBER_CHECK(arena.alloc(1024) != nullptr); // The whole capacity, exactly.

    arena.shutdown();
    EMBER_CHECK(!arena.is_initialized());
}

EMBER_TEST(Heap, DeferredObject)
{
    static mem::DeferredObject<Counted> s_deferred;
    Counted::s_constructed = 0;
    Counted::s_destroyed = 0;

    Counted& counted = s_deferred.construct(9u);
    EMBER_CHECK(&counted == &s_deferred.object);
    EMBER_CHECK_EQ(s_deferred.object.value, 9u);
    EMBER_CHECK_EQ(Counted::s_constructed, 1u);

    s_deferred.destroy();
    EMBER_CHECK_EQ(Counted::s_destroyed, 1u);
}

// The M1 gate: random alloc/free of mixed sizes and alignments returns every ledger to baseline.
EMBER_TEST(Heap, StressReturnsToBaseline)
{
    const mem::LedgerSnapshot baseline = mem::ledger_snapshot();

    struct Live
    {
        u8* pointer;
        usize size;
        u8 stamp;
    };

    constexpr u32 kSlots = 256;
    constexpr u32 kOperations = 20000;
    Live* live = static_cast<Live*>(mem::alloc(sizeof(Live) * kSlots, mem::Tag::Tests));
    std::memset(static_cast<void*>(live), 0, sizeof(Live) * kSlots);

    const mem::Alignment alignments[] = { mem::Alignment::Align8, mem::Alignment::Align8, mem::Alignment::Align16,
                                          mem::Alignment::Align64, mem::Alignment::Align128 };
    const mem::Tag tags[] = { mem::Tag::Tests, mem::Tag::Core, mem::Tag::Containers, mem::Tag::Assets };
    Random random{ 0xC0FFEEu };
    u32 corrupt = 0;

    for (u32 op = 0; op < kOperations; ++op)
    {
        Live& slot = live[random.below(kSlots)];

        if (slot.pointer != nullptr)
        {
            // The first and last byte still hold what was written: no neighbour overwrote them.
            corrupt += (slot.pointer[0] == slot.stamp && slot.pointer[slot.size - 1] == slot.stamp) ? 0u : 1u;
            mem::free(slot.pointer);
            slot.pointer = nullptr;
            continue;
        }

        const u32 kind = random.below(100);
        const usize size = 1 + (kind < 75   ? random.below(256)
                                : kind < 95 ? random.below(16 * 1024)
                                            : random.below(256 * 1024));
        const mem::Alignment alignment = alignments[random.below(5)];

        slot.pointer = static_cast<u8*>(mem::alloc(size, tags[random.below(4)], alignment));
        slot.size = size;
        slot.stamp = static_cast<u8>(op);
        corrupt += is_aligned(slot.pointer, mem::alignment_bytes(alignment)) ? 0u : 1u;
        slot.pointer[0] = slot.stamp;
        slot.pointer[size - 1] = slot.stamp;
    }

    for (u32 i = 0; i < kSlots; ++i)
    {
        mem::free(live[i].pointer);
    }

    mem::free(live);

    mem::Tag changed = mem::kInvalidTag;
    EMBER_CHECK_EQ(corrupt, 0u);
    EMBER_CHECK(mem::ledgers_equal(baseline, mem::ledger_snapshot(), &changed));
}

EMBER_TEST(Heap, ArenaStats)
{
    const mem::ArenaStats stats = mem::arena_stats();

#if EMBER_ENABLE_ASAN
    EMBER_CHECK(!stats.available); // ASan builds allocate from malloc.
#else                              // EMBER_ENABLE_ASAN
    EMBER_CHECK(stats.available);
    EMBER_CHECK(stats.arena_bytes > 16u * 1024u * 1024u);
    EMBER_CHECK(stats.arena_bytes <= mem::kMaxArenaBytes);
    EMBER_CHECK(stats.committed_bytes + stats.gap_bytes <= stats.arena_bytes);
    EMBER_CHECK(stats.peak_committed_bytes >= stats.committed_bytes);
#endif                             // EMBER_ENABLE_ASAN
}

#if EMBER_PLATFORM_PS2

// GCC may delete a malloc/free (or new/delete) pair outright, so the calls go through volatile
// function pointers and ::operator new (ps2-platform.md).
static void* (*volatile s_malloc)(usize) = &std::malloc;          // ember-lint: allow(raw-allocation)
static void* (*volatile s_calloc)(usize, usize) = &std::calloc;   // ember-lint: allow(raw-allocation)
static void* (*volatile s_realloc)(void*, usize) = &std::realloc; // ember-lint: allow(raw-allocation)
static void (*volatile s_free)(void*) = &std::free;               // ember-lint: allow(raw-allocation)

EMBER_TEST(Heap, LibcLedger)
{
    const mem::Stats before = mem::libc_stats();

    void* block = s_malloc(100);
    EMBER_REQUIRE(block != nullptr);
    EMBER_CHECK_EQ(mem::libc_stats().count, before.count + 1);

    block = s_realloc(block, 5000);
    EMBER_REQUIRE(block != nullptr);
    EMBER_CHECK_EQ(mem::libc_stats().count, before.count + 1);

    void* zeroed = s_calloc(10, 10);
    EMBER_CHECK(zeroed != nullptr && static_cast<u8*>(zeroed)[99] == 0);

    s_free(zeroed);
    s_free(block);
    EMBER_CHECK_EQ(mem::libc_stats().count, before.count);

    // calloc's count * size overflow is caught.
    EMBER_CHECK(s_calloc(static_cast<usize>(-1) / 2, 4) == nullptr);
}

EMBER_TEST(Heap, UntaggedNew)
{
    const mem::Stats before = mem::tag_stats(mem::Tag::Untagged);

    void* value = ::operator new(sizeof(u32)); // ember-lint: allow(raw-allocation)
    EMBER_REQUIRE(value != nullptr);

    #if EMBER_ENABLE_MEM_TRACKING
    EMBER_CHECK_EQ(mem::tag_stats(mem::Tag::Untagged).count, before.count + 1);
    #endif // EMBER_ENABLE_MEM_TRACKING

    ::operator delete(value); // ember-lint: allow(raw-allocation)
    EMBER_CHECK_EQ(mem::tag_stats(mem::Tag::Untagged).count, before.count);
}

// The heap's hold on the boot data (the embedded IOP modules) is checked by Iop.ReleaseBootData
// (unit/sys/iop_tests.cpp), which owns the release: tests do not run in file order.

    #if EMBER_ENABLE_MEM_TRACKING
EMBER_TEST(Heap, StackPaint)
{
    mem::check_stack(); // Fatal if the bottom 1 KiB was reached.

    const usize headroom = mem::stack_headroom();
    EMBER_CHECK(headroom > 64u * 1024u);
    EMBER_CHECK(headroom < 256u * 1024u);
}
    #endif // EMBER_ENABLE_MEM_TRACKING

#else // EMBER_PLATFORM_PS2

EMBER_TEST(Heap, NoBootDataOnPc)
{
    EMBER_CHECK_EQ(mem::release_boot_data(), 0u);
    EMBER_CHECK_EQ(mem::stack_headroom(), 0u);
    mem::check_stack();
}

#endif // EMBER_PLATFORM_PS2
