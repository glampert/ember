// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: array_tests.cpp
// Brief: Array and FixedArray: every member on trivial and non-trivial (Tracked) elements,
//        capacity limits, moves and copies, and span views.
// ================================================================================================

#include "ember/engine/containers/array.hpp"
#include "ember/engine/test/test.hpp"
#include "ember/engine/tests/unit/containers/tracked.hpp"

#include <span>
#include <type_traits>

using namespace ember;
using container_tests::Tracked;

namespace
{

// The live elements equal `expected`, in order.
template<typename A>
bool contents_are(const A& array, std::span<const s32> expected)
{
    if (array.size() != expected.size())
    {
        return false;
    }

    for (u32 i = 0; i < array.size(); ++i)
    {
        if (static_cast<s32>(array[i]) != expected[i])
        {
            return false;
        }
    }

    return true;
}

// The same for Tracked elements, compared by value().
template<typename A>
bool tracked_are(const A& array, std::span<const s32> expected)
{
    if (array.size() != expected.size())
    {
        return false;
    }

    for (u32 i = 0; i < array.size(); ++i)
    {
        if (array[i].value() != expected[i])
        {
            return false;
        }
    }

    return true;
}

static_assert(std::is_trivially_destructible_v<FixedArray<u32, 4>>);
static_assert(!std::is_trivially_destructible_v<FixedArray<Tracked, 4>>);
static_assert(!std::is_copy_constructible_v<Array<u32>>);
static_assert(std::is_move_constructible_v<Array<u32>>);

} // namespace

EMBER_TEST(Array, InitPushPop)
{
    Array<u32> array;
    EMBER_CHECK(!array.is_initialized());
    EMBER_REQUIRE(array.init(4, mem::Tag::Tests));

    EMBER_CHECK(array.is_initialized());
    EMBER_CHECK_EQ(array.capacity(), 4u);
    EMBER_CHECK(array.empty());

    array.push_back(1);
    array.push_back(2);
    EMBER_CHECK_EQ(array.emplace_back(3u), 3u);
    EMBER_CHECK_EQ(array.size(), 3u);
    EMBER_CHECK_EQ(array.front(), 1u);
    EMBER_CHECK_EQ(array.back(), 3u);

    EMBER_CHECK(array.try_push_back(4));
    EMBER_CHECK(array.full());
    EMBER_CHECK(!array.try_push_back(5));
    EMBER_CHECK_EQ(array.size(), 4u);
    EMBER_CHECK_EQ(array.back(), 4u);

    array.pop_back();
    EMBER_CHECK_EQ(array.back(), 3u);

    array.shutdown();
    EMBER_CHECK(!array.is_initialized());
    EMBER_CHECK_EQ(array.size(), 0u);
    array.shutdown(); // Twice is fine.
}

EMBER_TEST(Array, ConstructorInitializes)
{
    Array<u16> array{ 10, mem::Tag::Tests };
    EMBER_CHECK(array.is_initialized());
    EMBER_CHECK_EQ(array.capacity(), 10u);

    Array<Qword> qwords{ 3, mem::Tag::Tests };
    EMBER_CHECK_EQ(reinterpret_cast<usize>(qwords.data()) % 16, 0u); // aligned for T
}

EMBER_TEST(Array, InitTooLargeFailsCleanly)
{
    Array<u64> array;
    EMBER_CHECK(!array.init(0x7FFFFFFFu, mem::Tag::Tests));
    EMBER_CHECK(!array.is_initialized());
    EMBER_CHECK_EQ(array.capacity(), 0u);
}

EMBER_TEST(Array, EraseInsertResize)
{
    Array<s32> array{ 8, mem::Tag::Tests };

    for (s32 i = 0; i < 6; ++i)
    {
        array.push_back(i);
    }

    array.erase(1);
    const s32 after_erase[] = { 0, 2, 3, 4, 5 };
    EMBER_CHECK(contents_are(array, after_erase));

    array.erase_swap(0);
    const s32 after_swap[] = { 5, 2, 3, 4 };
    EMBER_CHECK(contents_are(array, after_swap));

    array.erase_swap(3); // The last element: nothing to swap.
    const s32 after_last[] = { 5, 2, 3 };
    EMBER_CHECK(contents_are(array, after_last));

    array.insert(1, 9);
    array.insert(4, 7);        // At the end.
    array.insert(0, array[2]); // An element of the array itself.
    const s32 after_insert[] = { 2, 5, 9, 2, 3, 7 };
    EMBER_CHECK(contents_are(array, after_insert));

    EMBER_CHECK(array.find(3) == &array[4]);
    EMBER_CHECK(array.contains(7));
    EMBER_CHECK(!array.contains(42));

    array.resize(3);
    const s32 after_shrink[] = { 2, 5, 9 };
    EMBER_CHECK(contents_are(array, after_shrink));

    array.resize(5); // Trivial: the new elements are uninitialized, only the size changes.
    EMBER_CHECK_EQ(array.size(), 5u);

    array.clear();
    EMBER_CHECK(array.empty());
}

EMBER_TEST(Array, AppendAndSpan)
{
    Array<u32> array{ 4, mem::Tag::Tests };
    array.push_back(10);

    const u32 values[] = { 1, 2, 3, 4, 5 };
    EMBER_CHECK_EQ(array.append(values), 3u); // Only three fit.
    EMBER_CHECK(array.full());
    EMBER_CHECK_EQ(array.append(values), 0u);

    const std::span<const u32> view = array;
    EMBER_CHECK_EQ(view.size(), 4u);
    EMBER_CHECK(view.data() == array.data());
    EMBER_CHECK_EQ(view[3], 3u);

    u32 sum = 0;

    for (const u32 value : array)
    {
        sum += value;
    }

    EMBER_CHECK_EQ(sum, 16u);
}

EMBER_TEST(Array, MoveTransfersStorage)
{
    Array<u32> array{ 4, mem::Tag::Tests };
    array.push_back(7);
    const u32* const storage = array.data();

    Array<u32> moved{ std::move(array) };
    EMBER_CHECK(!array.is_initialized());
    EMBER_CHECK_EQ(array.size(), 0u);
    EMBER_CHECK(moved.data() == storage);
    EMBER_CHECK_EQ(moved[0], 7u);

    Array<u32> assigned{ 2, mem::Tag::Tests }; // Its own storage is freed by the assignment.
    assigned = std::move(moved);
    EMBER_CHECK(assigned.data() == storage);
    EMBER_CHECK_EQ(assigned.capacity(), 4u);
    EMBER_CHECK(!moved.is_initialized());
}

EMBER_TEST(Array, NonTrivialElements)
{
    Tracked::reset_stats();

    {
        Array<Tracked> array{ 8, mem::Tag::Tests };

        for (s32 i = 0; i < 6; ++i)
        {
            array.emplace_back(i);
        }

        array.erase(2);
        array.erase_swap(0);
        array.insert(1, Tracked{ 42 });
        array.insert(0, array[3]);
        array.pop_back();
        const s32 after_edits[] = { 3, 5, 42, 1, 3 };
        EMBER_CHECK(tracked_are(array, after_edits));

        array.resize(7);
        const s32 after_grow[] = { 3, 5, 42, 1, 3, 0, 0 };
        EMBER_CHECK(tracked_are(array, after_grow));

        array.resize(2);
        EMBER_CHECK_EQ(Tracked::stats().live, 2);

        EMBER_CHECK(array.find(Tracked{ 5 }) == &array[1]);

        Array<Tracked> moved{ std::move(array) }; // Elements stay put: only the storage changes hands.
        EMBER_CHECK_EQ(Tracked::stats().live, 2);
        EMBER_CHECK_EQ(moved[1].value(), 5);
    } // The destructor destroys what is left.

    EMBER_CHECK_TRACKED_CLEAN();
}

EMBER_TEST(FixedArray, SameMembersInline)
{
    FixedArray<s32, 6> array;
    EMBER_CHECK_EQ(array.capacity(), 6u);
    EMBER_CHECK(array.empty());

    for (s32 i = 0; i < 6; ++i)
    {
        EMBER_CHECK(array.try_push_back(i * 10));
    }

    EMBER_CHECK(!array.try_push_back(99));
    array.erase(0);
    array.erase_swap(0);
    array.insert(2, 1);
    const s32 expected[] = { 50, 20, 1, 30, 40 };
    EMBER_CHECK(contents_are(array, expected));

    const s32 more[] = { 7, 8 };
    EMBER_CHECK_EQ(array.append(more), 1u);
    EMBER_CHECK_EQ(array.back(), 7);

    const std::span<s32> view = array;
    view[0] = -1;
    EMBER_CHECK_EQ(array[0], -1);
}

EMBER_TEST(FixedArray, CopyAndMove)
{
    Tracked::reset_stats();

    {
        FixedArray<Tracked, 8> array;

        for (s32 i = 1; i <= 3; ++i)
        {
            array.emplace_back(i);
        }

        FixedArray<Tracked, 8> copy{ array };
        const s32 expected[] = { 1, 2, 3 };
        EMBER_CHECK(tracked_are(copy, expected));
        EMBER_CHECK_EQ(Tracked::stats().live, 6); // Only the live elements were copied.

        copy[0] = Tracked{ 100 };
        EMBER_CHECK_EQ(array[0].value(), 1); // Independent.

        FixedArray<Tracked, 8> moved{ std::move(copy) };
        EMBER_CHECK(copy.empty());
        EMBER_CHECK_EQ(moved[0].value(), 100);
        EMBER_CHECK_EQ(Tracked::stats().live, 6);

        array = moved;
        EMBER_CHECK_EQ(array[0].value(), 100);
        array = std::move(moved);
        EMBER_CHECK(moved.empty());
        EMBER_CHECK_EQ(Tracked::stats().live, 3);

        const FixedArray<Tracked, 8>& same = array;
        array = same; // Self-assignment keeps the contents.
        EMBER_CHECK_EQ(array.size(), 3u);
    }

    EMBER_CHECK_TRACKED_CLEAN();
}

EMBER_TEST(FixedArray, TrivialCopy)
{
    FixedArray<u32, 16> array;
    array.push_back(5);
    array.push_back(6);

    FixedArray<u32, 16> copy = array;
    EMBER_CHECK_EQ(copy.size(), 2u);
    EMBER_CHECK_EQ(copy[1], 6u);
    EMBER_CHECK(copy.data() != array.data());
}
