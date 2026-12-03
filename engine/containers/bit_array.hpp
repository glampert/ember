// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: bit_array.hpp
// Brief: BitArray<N>: N bits in inline u32 words, with set/clear/test, a population count and
//        first-set/first-clear searches (count_trailing_zeros: plzcw on the EE).
//
// Bits past N in the last word always stay zero, so count() and find_first_clear() never see them.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/bits.hpp"
#include "ember/engine/types.hpp"

namespace ember
{

template<u32 N>
class BitArray final
{
    static_assert(N > 0, "BitArray needs at least one bit");

    static constexpr u32 kWordCount = (N + 31) / 32;
    static constexpr u32 kTailMask = (N % 32) == 0 ? 0xFFFFFFFFu : (1u << (N % 32)) - 1;

public:
    constexpr BitArray() = default;

    static constexpr u32 size() { return N; }

    bool test(u32 index) const
    {
        EMBER_ASSERT_MSG(index < N, "bit %u out of range (%u bits)", index, N);
        return (m_words[index >> 5] & bit_of(index)) != 0;
    }

    void set(u32 index)
    {
        EMBER_ASSERT_MSG(index < N, "bit %u out of range (%u bits)", index, N);
        m_words[index >> 5] |= bit_of(index);
    }

    void set(u32 index, bool value)
    {
        if (value)
        {
            set(index);
        }
        else
        {
            clear(index);
        }
    }

    void clear(u32 index)
    {
        EMBER_ASSERT_MSG(index < N, "bit %u out of range (%u bits)", index, N);
        m_words[index >> 5] &= ~bit_of(index);
    }

    void toggle(u32 index)
    {
        EMBER_ASSERT_MSG(index < N, "bit %u out of range (%u bits)", index, N);
        m_words[index >> 5] ^= bit_of(index);
    }

    void set_all()
    {
        for (u32& word : m_words)
        {
            word = 0xFFFFFFFFu;
        }

        m_words[kWordCount - 1] = kTailMask;
    }

    void clear_all()
    {
        for (u32& word : m_words)
        {
            word = 0;
        }
    }

    u32 count() const
    {
        u32 total = 0;

        for (const u32 word : m_words)
        {
            total += population_count(word);
        }

        return total;
    }

    bool any() const
    {
        for (const u32 word : m_words)
        {
            if (word != 0)
            {
                return true;
            }
        }

        return false;
    }

    bool none() const { return !any(); }
    bool all() const { return count() == N; }

    // The first set bit at or after `from`, or N when there is none.
    u32 find_first_set(u32 from = 0) const { return find_first(from, 0); }

    // The first clear bit at or after `from`, or N when there is none.
    u32 find_first_clear(u32 from = 0) const { return find_first(from, 0xFFFFFFFFu); }

    // The raw words, lowest bits first. Tests and serialization.
    const u32* words() const { return m_words; }
    static constexpr u32 word_count() { return kWordCount; }

    friend bool operator==(const BitArray&, const BitArray&) = default;

private:
    static constexpr u32 bit_of(u32 index) { return 1u << (index & 31); }

    // Searches the words XORed with `invert`: 0 finds set bits, all ones finds clear bits.
    u32 find_first(u32 from, u32 invert) const
    {
        if (from >= N)
        {
            return N;
        }

        u32 word_index = from >> 5;
        u32 word = (m_words[word_index] ^ invert) & (0xFFFFFFFFu << (from & 31));

        for (;;)
        {
            if (word_index == kWordCount - 1)
            {
                word &= kTailMask; // Inverted tail bits would read as clear.
            }

            if (word != 0)
            {
                return (word_index << 5) + count_trailing_zeros(word);
            }

            if (++word_index == kWordCount)
            {
                return N;
            }

            word = m_words[word_index] ^ invert;
        }
    }

    u32 m_words[kWordCount] = {};
};

} // namespace ember
