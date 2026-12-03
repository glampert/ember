// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: pool_tests.cpp
// Brief: Pool and Handle: create/get/destroy, stale handles after reuse, generation wrap, the full
//        pool, iteration over live objects, non-trivial objects, handles as HashMap keys.
// ================================================================================================

#include "ember/engine/containers/hash_map.hpp"
#include "ember/engine/containers/pool.hpp"
#include "ember/engine/test/test.hpp"
#include "ember/engine/tests/unit/containers/tracked.hpp"

using namespace ember;
using container_tests::Tracked;

namespace
{

// The handle resolves to `value` (one lookup, so GCC's null-dereference analysis can follow it).
template<typename T>
bool resolves_to(const Pool<T>& pool, Handle<T> handle, const T& value)
{
    const T* const object = pool.get(handle);
    return object != nullptr && *object == value;
}

} // namespace

EMBER_TEST(Pool, CreateGetDestroy)
{
    Pool<u32> pool;
    EMBER_CHECK(pool.get(Handle<u32>::make(0, 1)) == nullptr); // Uninitialized.
    EMBER_CHECK(!pool.try_create(1u).is_valid());
    EMBER_REQUIRE(pool.init(4, mem::Tag::Tests));

    Handle<u32> handles[4];

    for (u32 i = 0; i < 4; ++i)
    {
        handles[i] = pool.create(i * 10);
        EMBER_CHECK(handles[i].is_valid());
        EMBER_CHECK_EQ(handles[i].generation(), 1u);
    }

    EMBER_CHECK(pool.full());
    EMBER_CHECK(pool.try_create(99u) == kInvalidHandle<u32>);
    EMBER_CHECK(resolves_to(pool, handles[2], 20u));
    EMBER_CHECK(handles[0] != handles[1]);

    pool.destroy(handles[1]);
    EMBER_CHECK(pool.get(handles[1]) == nullptr);
    EMBER_CHECK(!pool.contains(handles[1]));
    EMBER_CHECK_EQ(pool.size(), 3u);

    // The freed slot is reused with the next generation; the old handle stays stale.
    const Handle<u32> reused = pool.create(77u);
    EMBER_CHECK_EQ(reused.index(), handles[1].index());
    EMBER_CHECK_EQ(reused.generation(), 2u);
    EMBER_CHECK(pool.get(handles[1]) == nullptr);
    EMBER_CHECK(resolves_to(pool, reused, 77u));

    // Out-of-range index and the invalid handle.
    EMBER_CHECK(pool.get(Handle<u32>::make(4, 1)) == nullptr);
    EMBER_CHECK(pool.get(kInvalidHandle<u32>) == nullptr);
    EMBER_CHECK(pool.get(Handle<u32>{}) == nullptr);
}

EMBER_TEST(Pool, HandleLayout)
{
    const Handle<u32> handle = Handle<u32>::make(0xFFFFF, 0xFFF);
    EMBER_CHECK_EQ(handle.index(), 0xFFFFFu);
    EMBER_CHECK_EQ(handle.generation(), 0xFFFu);
    EMBER_CHECK_EQ(handle.value, 0xFFFFFFFFu);
    EMBER_CHECK(!Handle<u32>{}.is_valid());
    EMBER_CHECK_EQ(kInvalidHandle<u32>.value, 0u);
}

EMBER_TEST(Pool, GenerationWrapsAndSkipsZero)
{
    Pool<u32> pool{ 1, mem::Tag::Tests };
    Handle<u32> handle = pool.create(0u);
    const Handle<u32> first = handle;
    bool ok = true;

    for (u32 round = 1; round <= 5000; ++round)
    {
        pool.destroy(handle);
        handle = pool.create(round);

        // Generations run 1..4095 and wrap back to 1: never 0, so never the invalid handle.
        const u32 expected = round % Handle<u32>::kMaxGeneration + 1;
        ok = ok && handle.generation() == expected && handle.index() == 0 && handle.is_valid();
        ok = ok && resolves_to(pool, handle, round);
    }

    EMBER_CHECK(ok);

    // 4095 reuses bring a handle's generation round again: the documented limit.
    Pool<u32> wrap{ 1, mem::Tag::Tests };
    const Handle<u32> original = wrap.create(1u);
    Handle<u32> current = original;

    for (u32 i = 0; i < Handle<u32>::kMaxGeneration; ++i)
    {
        wrap.destroy(current);
        current = wrap.create(2u);
    }

    EMBER_CHECK(current == original);
    EMBER_CHECK(first.generation() == 1u);
}

EMBER_TEST(Pool, IterationSkipsDeadSlots)
{
    Pool<u32> pool{ 8, mem::Tag::Tests };
    Handle<u32> handles[6];

    for (u32 i = 0; i < 6; ++i)
    {
        handles[i] = pool.create(i);
    }

    pool.destroy(handles[0]);
    pool.destroy(handles[2]);
    pool.destroy(handles[4]);

    u32 count = 0;
    u32 sum = 0;
    bool handles_match = true;

    for (u32& value : pool)
    {
        ++count;
        sum += value;
        handles_match = handles_match && pool.handle_of(value) == handles[value];
    }

    EMBER_CHECK_EQ(count, 3u);
    EMBER_CHECK_EQ(sum, 1u + 3u + 5u);
    EMBER_CHECK(handles_match);

    const Pool<u32>& view = pool;
    u32 const_count = 0;

    for (const u32& value : view)
    {
        const_count += value != 0 ? 1u : 0u;
    }

    EMBER_CHECK_EQ(const_count, 3u);
}

EMBER_TEST(Pool, NonTrivialObjects)
{
    Tracked::reset_stats();

    {
        Pool<Tracked> pool{ 4, mem::Tag::Tests };
        const Handle<Tracked> a = pool.create(1);
        const Handle<Tracked> b = pool.create(2);
        pool.create(3);

        pool.destroy(a);
        EMBER_CHECK_EQ(Tracked::stats().live, 2);
        EMBER_CHECK(resolves_to(pool, b, Tracked{ 2 }));

        Pool<Tracked> moved{ std::move(pool) };
        EMBER_CHECK(!pool.is_initialized());
        EMBER_CHECK(resolves_to(moved, b, Tracked{ 2 }));
        // Two live objects are left for shutdown in the destructor.
    }

    EMBER_CHECK_TRACKED_CLEAN();
}

EMBER_TEST(Pool, HandlesAsHashMapKeys)
{
    Pool<u32> pool{ 4, mem::Tag::Tests };
    HashMap<Handle<u32>, u32> names{ 4, mem::Tag::Tests };

    const Handle<u32> a = pool.create(1u);
    const Handle<u32> b = pool.create(2u);
    names.insert(a, 10);
    names.insert(b, 20);

    const u32* const name = names.find(b);
    EMBER_CHECK(name != nullptr && *name == 20);
    EMBER_CHECK(!names.contains(kInvalidHandle<u32>));
}
