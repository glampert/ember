// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: hash_map_tests.cpp
// Brief: HashMap: insert/find/erase/overwrite, sizing, forced collisions and wrap-around at the
//        table end, backward-shift erase in the middle of a run, a randomized run against a
//        linear-search model, non-trivial values, StringId and pointer keys.
// ================================================================================================

#include "ember/engine/containers/array.hpp"
#include "ember/engine/containers/hash_map.hpp"
#include "ember/engine/string_id.hpp"
#include "ember/engine/test/test.hpp"
#include "ember/engine/tests/unit/containers/tracked.hpp"

using namespace ember;
using container_tests::Random;
using container_tests::Tracked;

namespace
{

// Every key in one run.
struct ConstantHash
{
    u32 operator()(u32) const { return 7; }
};

// The home slot is chosen by the key's upper half: key = (home << 16) | id.
struct HomeHash
{
    u32 operator()(u32 key) const { return key >> 16; }
};

// Four consecutive keys share a home: long runs everywhere.
struct ClusterHash
{
    u32 operator()(u32 key) const { return key / 4; }
};

// `key` is present with `value` (one lookup, so GCC's null-dereference analysis can follow it).
template<typename Map, typename K, typename V>
bool has(const Map& map, const K& key, const V& value)
{
    const auto* const found = map.find(key);
    return found != nullptr && *found == value;
}

constexpr u32 home_key(u32 home, u32 id)
{
    return (home << 16) | id;
}

struct Pair
{
    u32 key;
    u32 value;

    bool operator==(const Pair&) const = default;
};

// The model: a linear-search array of pairs.
template<u32 N>
Pair* model_find(FixedArray<Pair, N>& model, u32 key)
{
    for (Pair& pair : model)
    {
        if (pair.key == key)
        {
            return &pair;
        }
    }

    return nullptr;
}

// Random inserts, overwrites, erases and finds on keys [0, 300) into a map of at most 200 entries,
// checked against the model at every step and fully every 100 steps.
template<typename H>
bool random_against_model(u32 seed)
{
    constexpr u32 kMax = 200;
    HashMap<u32, u32, H> map{ kMax, mem::Tag::Tests };
    FixedArray<Pair, kMax> model;
    Random random{ seed };
    bool ok = true;

    for (u32 step = 0; step < 4000 && ok; ++step)
    {
        const u32 key = random.below(300);
        const u32 value = random.next();
        Pair* const known = model_find(model, key);

        switch (random.below(3))
        {
        case 0: // insert or overwrite
            if (known != nullptr)
            {
                ok = ok && *map.insert(key, value) == value;
                known->value = value;
            }
            else if (!model.full())
            {
                ok = ok && *map.insert(key, value) == value;
                model.push_back({ key, value });
            }
            else
            {
                ok = ok && map.try_insert(key, value) == nullptr;
            }
            break;

        case 1: // erase
            ok = ok && map.erase(key) == (known != nullptr);

            if (known != nullptr)
            {
                model.erase_swap(static_cast<u32>(known - model.data()));
            }
            break;

        default: // find
            ok = ok && (map.find(key) == nullptr) == (known == nullptr);
            ok = ok && (known == nullptr || has(map, key, known->value));
            break;
        }

        ok = ok && map.size() == model.size();

        if (step % 100 == 99)
        {
            for (const Pair& pair : model)
            {
                const u32* const found = map.find(pair.key);
                ok = ok && found != nullptr && *found == pair.value;
            }

            u32 iterated = 0;

            for (auto [map_key, map_value] : map)
            {
                const Pair* const pair = model_find(model, map_key);
                ok = ok && pair != nullptr && pair->value == map_value;
                ++iterated;
            }

            ok = ok && iterated == model.size();
        }
    }

    return ok;
}

} // namespace

EMBER_TEST(HashMap, InsertFindErase)
{
    HashMap<u32, u32> map;
    EMBER_CHECK(map.find(1) == nullptr); // Uninitialized: empty.
    EMBER_REQUIRE(map.init(64, mem::Tag::Tests));
    EMBER_CHECK_EQ(map.max_size(), 64u);
    EMBER_CHECK_EQ(map.slot_count(), 128u); // ceil(64 * 4 / 3) = 86, rounded up.

    for (u32 key = 1; key <= 64; ++key)
    {
        EMBER_CHECK_EQ(*map.insert(key, key * 10), key * 10);
    }

    EMBER_CHECK(map.full());
    EMBER_CHECK(map.try_insert(1000, 1) == nullptr);
    EMBER_CHECK(!map.contains(1000));

    u32* const overwritten = map.try_insert(5, 7); // An existing key is not "new", even when full.
    EMBER_CHECK(overwritten != nullptr && *overwritten == 7);
    EMBER_CHECK_EQ(map.size(), 64u);

    for (u32 key = 2; key <= 64; key += 2)
    {
        EMBER_CHECK(map.erase(key));
    }

    EMBER_CHECK(!map.erase(2));
    EMBER_CHECK_EQ(map.size(), 32u);

    bool odd_found = true;

    for (u32 key = 1; key <= 64; key += 2)
    {
        const u32* const value = map.find(key);
        odd_found = odd_found && value != nullptr && *value == (key == 5 ? 7 : key * 10);
        odd_found = odd_found && !map.contains(key + 1);
    }

    EMBER_CHECK(odd_found);

    map.clear();
    EMBER_CHECK(map.empty());
    EMBER_CHECK(map.find(1) == nullptr);
}

EMBER_TEST(HashMap, Sizing)
{
    HashMap<u32, u8> one{ 1, mem::Tag::Tests };
    HashMap<u32, u8> three{ 3, mem::Tag::Tests };
    HashMap<u32, u8> six{ 6, mem::Tag::Tests };
    HashMap<u32, u8> seven{ 7, mem::Tag::Tests };

    EMBER_CHECK_EQ(one.slot_count(), 2u);
    EMBER_CHECK_EQ(three.slot_count(), 4u);
    EMBER_CHECK_EQ(six.slot_count(), 8u);
    EMBER_CHECK_EQ(seven.slot_count(), 16u); // 7 > 3/4 of 8.

    // max_size() entries fit and every one is found.
    bool ok = true;

    for (u32 key = 0; key < 7; ++key)
    {
        ok = ok && seven.try_insert(key * 1000, static_cast<u8>(key)) != nullptr;
    }

    for (u32 key = 0; key < 7; ++key)
    {
        ok = ok && has(seven, key * 1000, static_cast<u8>(key));
    }

    EMBER_CHECK(ok);
}

EMBER_TEST(HashMap, InitTooLargeFailsCleanly)
{
    HashMap<u64, u64> map;
    EMBER_CHECK(!map.init(HashMap<u64, u64>::kMaxElements, mem::Tag::Tests));
    EMBER_CHECK(!map.is_initialized());
}

EMBER_TEST(HashMap, OneRunOfCollisions)
{
    HashMap<u32, u32, ConstantHash> map{ 12, mem::Tag::Tests };
    EMBER_CHECK_EQ(map.slot_count(), 16u);

    for (u32 key = 0; key < 12; ++key)
    {
        map.insert(key, key + 100);
    }

    // Erase from the start, the middle and the end of the run.
    EMBER_CHECK(map.erase(0));
    EMBER_CHECK(map.erase(6));
    EMBER_CHECK(map.erase(11));

    bool ok = true;

    for (u32 key = 0; key < 12; ++key)
    {
        const bool erased = key == 0 || key == 6 || key == 11;
        const u32* const value = map.find(key);
        ok = ok && (erased ? value == nullptr : value != nullptr && *value == key + 100);
    }

    EMBER_CHECK(ok);
    EMBER_CHECK_EQ(map.size(), 9u);

    for (u32 key = 0; key < 12; ++key)
    {
        map.erase(key);
    }

    EMBER_CHECK(map.empty());
}

EMBER_TEST(HashMap, RunWrapsAtTableEnd)
{
    HashMap<u32, u32, HomeHash> map{ 6, mem::Tag::Tests };
    EMBER_REQUIRE(map.slot_count() == 8);

    // Five keys with home 6 fill slots 6, 7, 0, 1, 2; one with home 7 lands in 3.
    for (u32 id = 0; id < 5; ++id)
    {
        map.insert(home_key(6, id), id);
    }

    map.insert(home_key(7, 9), 9);

    EMBER_CHECK(map.erase(home_key(6, 0))); // Shifts the run back across the end.
    EMBER_CHECK(map.erase(home_key(6, 3)));

    bool ok = has(map, home_key(7, 9), 9u);

    const u32 kept[] = { 1, 2, 4 };

    for (const u32 id : kept)
    {
        ok = ok && has(map, home_key(6, id), id);
    }

    EMBER_CHECK(ok);
    EMBER_CHECK(!map.contains(home_key(6, 0)));
    EMBER_CHECK(!map.contains(home_key(6, 3)));
}

EMBER_TEST(HashMap, BackwardShiftKeepsEntriesAtHome)
{
    HashMap<u32, u32, HomeHash> map{ 6, mem::Tag::Tests };

    // Slots 2..5: A (home 2), B (home 2), C (home 4), D (home 2). Erasing A pulls B back, leaves C
    // in its home slot and pulls D past it into the slot B left.
    const u32 a = home_key(2, 1);
    const u32 b = home_key(2, 2);
    const u32 c = home_key(4, 3);
    const u32 d = home_key(2, 4);
    map.insert(a, 1);
    map.insert(b, 2);
    map.insert(c, 3);
    map.insert(d, 4);

    EMBER_CHECK(map.erase(a));
    EMBER_CHECK(!map.contains(a));
    EMBER_CHECK(has(map, b, 2u));
    EMBER_CHECK(has(map, c, 3u));
    EMBER_CHECK(has(map, d, 4u));
}

EMBER_TEST(HashMap, RandomAgainstModel)
{
    EMBER_CHECK(random_against_model<Hash<u32>>(0xC0FFEEu));
    EMBER_CHECK(random_against_model<ClusterHash>(0x1234567u));
    EMBER_CHECK(random_against_model<HomeHash>(0x89ABCDu)); // Keys < 65536: one long run from slot 1.
}

EMBER_TEST(HashMap, NonTrivialValues)
{
    Tracked::reset_stats();

    {
        HashMap<u32, Tracked, ConstantHash> map{ 8, mem::Tag::Tests };

        for (u32 key = 0; key < 8; ++key)
        {
            map.insert(key, Tracked{ static_cast<s32>(key) });
        }

        map.insert(3, Tracked{ 33 }); // Overwrite.
        EMBER_CHECK(map.erase(0));    // Relocates the whole run.
        EMBER_CHECK(map.erase(5));
        EMBER_CHECK_EQ(Tracked::stats().live, 6);
        EMBER_CHECK(has(map, 3u, Tracked{ 33 }));
        EMBER_CHECK(has(map, 7u, Tracked{ 7 }));

        HashMap<u32, Tracked, ConstantHash> moved{ std::move(map) };
        EMBER_CHECK(!map.is_initialized());
        EMBER_CHECK_EQ(moved.size(), 6u);

        moved.clear();
        EMBER_CHECK_EQ(Tracked::stats().live, 0);
        moved.insert(1, Tracked{ 1 }); // Left for the destructor.
    }

    EMBER_CHECK_TRACKED_CLEAN();
}

EMBER_TEST(HashMap, StringIdAndPointerKeys)
{
    using namespace ember::literals;

    HashMap<StringId, u32> ids{ 16, mem::Tag::Tests };
    ids.insert("Transform"_sid, 1);
    ids.insert("Mesh"_sid, 2);
    ids.insert(StringId{ "Camera" }, 3);
    EMBER_CHECK(has(ids, "Mesh"_sid, 2u));
    EMBER_CHECK(has(ids, "Camera"_sid, 3u));
    EMBER_CHECK(!ids.contains("Light"_sid));

    const u32 objects[4] = {};
    HashMap<const u32*, u32> pointers{ 4, mem::Tag::Tests };

    for (u32 i = 0; i < 4; ++i)
    {
        pointers.insert(&objects[i], i);
    }

    EMBER_CHECK(has(pointers, &objects[2], 2u));

    u32 sum = 0;
    const HashMap<const u32*, u32>& view = pointers;

    for (auto [key, value] : view)
    {
        sum += value;
        EMBER_CHECK(key == &objects[value]);
    }

    EMBER_CHECK_EQ(sum, 6u);
}

EMBER_TEST(HashMap, StringViewKeys)
{
    // The map holds views into a pool that outlives it; lookups may come from any other storage.
    const char pool[] = "dataDATAdata/sub";
    HashMap<std::string_view, u32> paths{ 8, mem::Tag::Tests };
    paths.insert(std::string_view{ pool, 4 }, 1);     // "data"
    paths.insert(std::string_view{ pool + 4, 4 }, 2); // "DATA": case matters
    paths.insert(std::string_view{ pool + 8, 8 }, 3); // "data/sub"
    paths.insert(std::string_view{}, 4);              // the empty key

    const char lookup[] = "data/sub";
    EMBER_CHECK(has(paths, std::string_view{ lookup, 4 }, 1u));
    EMBER_CHECK(has(paths, std::string_view{ "DATA" }, 2u));
    EMBER_CHECK(has(paths, std::string_view{ lookup }, 3u));
    EMBER_CHECK(has(paths, std::string_view{}, 4u));
    EMBER_CHECK(!paths.contains(std::string_view{ "dat" }));
    EMBER_CHECK_EQ(paths.size(), 4u);
}
