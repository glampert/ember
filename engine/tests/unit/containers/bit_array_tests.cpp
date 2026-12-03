// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: bit_array_tests.cpp
// Brief: BitArray: tail bits of a size that is not a multiple of 32, searches from every start
//        against a reference loop, counts.
// ================================================================================================

#include "ember/engine/containers/bit_array.hpp"
#include "ember/engine/test/test.hpp"
#include "ember/engine/tests/unit/containers/tracked.hpp"

using namespace ember;
using container_tests::Random;

namespace
{

template<u32 N>
u32 reference_find(const BitArray<N>& bits, u32 from, bool value)
{
    for (u32 i = from; i < N; ++i)
    {
        if (bits.test(i) == value)
        {
            return i;
        }
    }

    return N;
}

// Every start position, set and clear, against the reference.
template<u32 N>
bool searches_match(const BitArray<N>& bits)
{
    for (u32 from = 0; from <= N; ++from)
    {
        if (bits.find_first_set(from) != reference_find(bits, from, true) ||
            bits.find_first_clear(from) != reference_find(bits, from, false))
        {
            return false;
        }
    }

    return true;
}

} // namespace

EMBER_TEST(BitArray, SetClearTest)
{
    BitArray<70> bits;
    EMBER_CHECK(bits.none());
    EMBER_CHECK_EQ(bits.size(), 70u);
    EMBER_CHECK_EQ(bits.word_count(), 3u);

    bits.set(0);
    bits.set(33);
    bits.set(69);
    EMBER_CHECK_EQ(bits.count(), 3u);
    EMBER_CHECK(bits.test(33));
    EMBER_CHECK(!bits.test(34));

    EMBER_CHECK_EQ(bits.find_first_set(), 0u);
    EMBER_CHECK_EQ(bits.find_first_set(1), 33u);
    EMBER_CHECK_EQ(bits.find_first_set(34), 69u);
    EMBER_CHECK_EQ(bits.find_first_set(70), 70u);

    bits.clear(33);
    bits.toggle(1);
    bits.toggle(0);
    bits.set(2, true);
    bits.set(69, false);
    EMBER_CHECK_EQ(bits.count(), 2u);
    EMBER_CHECK_EQ(bits.find_first_set(), 1u);
    EMBER_CHECK_EQ(bits.find_first_clear(), 0u);
}

EMBER_TEST(BitArray, TailBitsStayClear)
{
    BitArray<70> bits;
    bits.set_all();
    EMBER_CHECK(bits.all());
    EMBER_CHECK_EQ(bits.count(), 70u);
    EMBER_CHECK_EQ(bits.words()[2], 0x3Fu); // 70 - 64 bits in the last word.
    EMBER_CHECK_EQ(bits.find_first_clear(), 70u);

    bits.clear(5);
    EMBER_CHECK_EQ(bits.find_first_clear(), 5u);
    EMBER_CHECK_EQ(bits.find_first_clear(6), 70u);

    bits.clear_all();
    EMBER_CHECK(bits.none());
    EMBER_CHECK_EQ(bits.find_first_set(), 70u);
}

EMBER_TEST(BitArray, SearchesMatchReference)
{
    Random random{ 0xB175u };
    BitArray<70> odd;
    BitArray<64> whole;
    BitArray<1> single;
    bool ok = true;

    for (u32 round = 0; round < 40; ++round)
    {
        // Sparse in some rounds, dense in others.
        const u32 density = 1 + round % 4;

        for (u32 i = 0; i < 70; ++i)
        {
            odd.set(i, random.below(5) < density);
        }

        for (u32 i = 0; i < 64; ++i)
        {
            whole.set(i, random.below(5) < density);
        }

        single.set(0, random.below(2) == 0);

        ok = ok && searches_match(odd) && searches_match(whole) && searches_match(single);
    }

    EMBER_CHECK(ok);
}

EMBER_TEST(BitArray, Equality)
{
    BitArray<40> a;
    BitArray<40> b;
    a.set(39);
    EMBER_CHECK(!(a == b));
    b.set(39);
    EMBER_CHECK(a == b);
}
