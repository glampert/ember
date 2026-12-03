// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: ring_buffer_tests.cpp
// Brief: RingBuffer: FIFO order across many wraps, push_overwrite, indexing and iteration from the
//        oldest element, copies and moves of non-trivial elements.
// ================================================================================================

#include "ember/engine/containers/ring_buffer.hpp"
#include "ember/engine/test/test.hpp"
#include "ember/engine/tests/unit/containers/tracked.hpp"

#include <type_traits>

using namespace ember;
using container_tests::Random;
using container_tests::Tracked;

static_assert(std::is_trivially_destructible_v<RingBuffer<u32, 4>>);
static_assert(!std::is_trivially_destructible_v<RingBuffer<Tracked, 4>>);

EMBER_TEST(RingBuffer, Fifo)
{
    RingBuffer<u32, 8> ring;
    EMBER_CHECK(ring.empty());
    EMBER_CHECK_EQ(ring.capacity(), 8u);

    for (u32 i = 1; i <= 8; ++i)
    {
        ring.push_back(i);
    }

    EMBER_CHECK(ring.full());
    EMBER_CHECK(!ring.try_push_back(9));
    EMBER_CHECK_EQ(ring.front(), 1u);
    EMBER_CHECK_EQ(ring.back(), 8u);

    for (u32 i = 1; i <= 8; ++i)
    {
        EMBER_CHECK_EQ(ring.front(), i);
        ring.pop_front();
    }

    EMBER_CHECK(ring.empty());
}

EMBER_TEST(RingBuffer, WrapsAgainstModel)
{
    RingBuffer<u32, 16> ring;
    Random random{ 0x51A7u };
    u32 next_push = 0; // The ring holds next_pop .. next_push - 1.
    u32 next_pop = 0;
    bool ok = true;

    for (u32 step = 0; step < 2000; ++step)
    {
        if (random.below(2) == 0 && !ring.full())
        {
            ring.push_back(next_push++);
        }
        else if (!ring.empty())
        {
            ok = ok && ring.front() == next_pop;
            ring.pop_front();
            ++next_pop;
        }

        ok = ok && ring.size() == next_push - next_pop;

        for (u32 i = 0; i < ring.size(); ++i)
        {
            ok = ok && ring[i] == next_pop + i;
        }
    }

    EMBER_CHECK(ok);
    EMBER_CHECK(next_push > 500); // Many trips round the 16 slots.
}

EMBER_TEST(RingBuffer, PushOverwriteDropsOldest)
{
    RingBuffer<u32, 4> ring;
    u32 dropped = 0;

    for (u32 i = 1; i <= 10; ++i)
    {
        dropped += ring.push_overwrite(i) ? 1u : 0u;
    }

    EMBER_CHECK_EQ(dropped, 6u);
    EMBER_CHECK_EQ(ring.size(), 4u);

    u32 expected = 7;
    bool in_order = true;

    for (const u32 value : ring)
    {
        in_order = in_order && value == expected++;
    }

    EMBER_CHECK(in_order);
    EMBER_CHECK_EQ(expected, 11u);

    ring.pop_back();
    EMBER_CHECK_EQ(ring.back(), 9u);
    ring.clear();
    EMBER_CHECK(ring.empty());
}

EMBER_TEST(RingBuffer, NonTrivialElements)
{
    Tracked::reset_stats();

    {
        RingBuffer<Tracked, 4> ring;

        for (s32 i = 0; i < 6; ++i)
        {
            ring.push_overwrite(Tracked{ i }); // Wraps and drops 0 and 1.
        }

        EMBER_CHECK_EQ(ring.front().value(), 2);
        EMBER_CHECK_EQ(Tracked::stats().live, 4);

        ring.push_overwrite(ring.front()); // The value being dropped.
        EMBER_CHECK_EQ(ring.back().value(), 2);
        EMBER_CHECK_EQ(ring.front().value(), 3);

        RingBuffer<Tracked, 4> copy{ ring }; // Copies in order from the oldest.
        EMBER_CHECK_EQ(copy[0].value(), 3);
        EMBER_CHECK_EQ(copy[3].value(), 2);

        RingBuffer<Tracked, 4> moved{ std::move(copy) };
        EMBER_CHECK(copy.empty());
        EMBER_CHECK_EQ(moved[1].value(), 4);

        ring.pop_front();
        ring = moved;
        EMBER_CHECK_EQ(ring.size(), 4u);
        EMBER_CHECK_EQ(Tracked::stats().live, 8);

        EMBER_CHECK(ring.try_push_back(Tracked{ 9 }) == false);
    }

    EMBER_CHECK_TRACKED_CLEAN();
}
