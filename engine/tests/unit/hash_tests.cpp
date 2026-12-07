// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: hash_tests.cpp
// Brief: FNV-1a 32/64 against the published FNV test vectors, and the murmur3 fmix finalizers.
//        The asset tools hash with the same functions, so these values must never change.
// ================================================================================================

#include "ember/engine/hash.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;

// Compile-time evaluation is part of the contract.
static_assert(fnv1a32("") == kFnv1a32Basis);
static_assert(fnv1a32("a") == 0xE40C292Cu);
static_assert(fnv1a64("a") == 0xAF63DC4C8601EC8Cull);
static_assert(hash_u32(1) == 0x514E28B7u);

EMBER_TEST(Hash, Fnv1a32Vectors)
{
    EMBER_CHECK_EQ(fnv1a32(""), 0x811C9DC5u);
    EMBER_CHECK_EQ(fnv1a32("a"), 0xE40C292Cu);
    EMBER_CHECK_EQ(fnv1a32("foobar"), 0xBF9CF968u);
    EMBER_CHECK_EQ(fnv1a32("Transform"), 0xAD82ABBBu);
}

EMBER_TEST(Hash, Fnv1a64Vectors)
{
    EMBER_CHECK_EQ(fnv1a64(""), 0xCBF29CE484222325ull);
    EMBER_CHECK_EQ(fnv1a64("a"), 0xAF63DC4C8601EC8Cull);
    EMBER_CHECK_EQ(fnv1a64("foobar"), 0x85944171F73967E8ull);
}

EMBER_TEST(Hash, Fnv1aContinues)
{
    // Hashing "foo" then continuing with "bar" equals hashing "foobar".
    EMBER_CHECK_EQ(fnv1a32("bar", fnv1a32("foo")), fnv1a32("foobar"));
    EMBER_CHECK_EQ(fnv1a64("bar", fnv1a64("foo")), fnv1a64("foobar"));
}

EMBER_TEST(Hash, Fnv1aBytesMatchesText)
{
    const char text[] = "foobar";
    const u8 bytes[] = { 0x00, 0xFF, 0x80, 0x7F };

    EMBER_CHECK_EQ(fnv1a32_bytes(text, 6), fnv1a32("foobar"));
    EMBER_CHECK_EQ(fnv1a64_bytes(text, 6), fnv1a64("foobar"));
    EMBER_CHECK_EQ(fnv1a32_bytes(text, 0), kFnv1a32Basis);

    // Bytes above 0x7F hash as unsigned on both platforms (char is signed on the EE and x86).
    const char high[] = { static_cast<char>(0x00), static_cast<char>(0xFF), static_cast<char>(0x80), 0x7F };
    EMBER_CHECK_EQ(fnv1a32_bytes(bytes, 4), fnv1a32(std::string_view{ high, 4 }));
}

EMBER_TEST(Hash, Fmix32)
{
    EMBER_CHECK_EQ(hash_u32(0), 0u);
    EMBER_CHECK_EQ(hash_u32(1), 0x514E28B7u);
    EMBER_CHECK_EQ(hash_u32(2), 0x30F4C306u);
    EMBER_CHECK_EQ(hash_u32(0xFFFFFFFFu), 0x81F16F39u);
    EMBER_CHECK_EQ(hash_u32(0x12345678u), 0xE37CD1BCu);
}

EMBER_TEST(Hash, Fmix64)
{
    EMBER_CHECK_EQ(hash_u64(0), 0ull);
    EMBER_CHECK_EQ(hash_u64(1), 0xB456BCFC34C2CB2Cull);
    EMBER_CHECK_EQ(hash_u64(0xFFFFFFFFFFFFFFFFull), 0x64B5720B4B825F21ull);
    EMBER_CHECK_EQ(hash_u64(0x0123456789ABCDEFull), 0x87CBFBFE89022CEAull);
}

EMBER_TEST(Hash, Fmix32SpreadsSequentialKeys)
{
    // Sequential keys must reach every bucket of a small power-of-two table evenly enough.
    constexpr u32 kBuckets = 64;
    u32 counts[kBuckets] = {};

    for (u32 key = 0; key < kBuckets * 16; ++key)
    {
        ++counts[hash_u32(key) & (kBuckets - 1)];
    }

    for (u32 bucket = 0; bucket < kBuckets; ++bucket)
    {
        EMBER_CHECK(counts[bucket] >= 4 && counts[bucket] <= 32);
    }
}

EMBER_TEST(Hash, DefaultHasher)
{
    enum class Small : u8
    {
        A = 3,
    };

    const u32 objects[2] = {};

    EMBER_CHECK_EQ(Hash<u32>{}(5u), hash_u32(5u));
    EMBER_CHECK_EQ(Hash<s16>{}(static_cast<s16>(5)), hash_u32(5u));
    EMBER_CHECK_EQ(Hash<Small>{}(Small::A), hash_u32(3u));

    const u64 wide = hash_u64(0x123456789ull);
    EMBER_CHECK_EQ(Hash<u64>{}(0x123456789ull), static_cast<u32>(wide ^ (wide >> 32)));

    EMBER_CHECK(Hash<const u32*>{}(&objects[0]) != Hash<const u32*>{}(&objects[1]));
}

EMBER_TEST(Hash, TextKeysHashTheirBytes)
{
    // The text's bytes, not where they live: equal text in two buffers hashes the same.
    const char first[] = "data/maps/e1m1.bsp";
    const char second[] = "xdata/maps/e1m1.bsp";
    const std::string_view a{ first };
    const std::string_view b{ second + 1 };

    EMBER_CHECK_EQ(Hash<std::string_view>{}(a), fnv1a32(a));
    EMBER_CHECK_EQ(Hash<std::string_view>{}(a), Hash<std::string_view>{}(b));
    EMBER_CHECK(Hash<std::string_view>{}(a) != Hash<std::string_view>{}(a.substr(1)));
    EMBER_CHECK_EQ(Hash<std::string_view>{}({}), kFnv1a32Basis);
}
