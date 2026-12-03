// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: tracked.hpp
// Brief: Test support for the container tests: Tracked, an element type that counts live objects
//        and catches double destruction and use after destruction, and a small seeded random
//        generator.
//
//   Tracked::reset_stats();
//   { Array<Tracked> array(8, mem::Tag::Tests); ... }   // containers go out of scope first
//   EMBER_CHECK_TRACKED_CLEAN();                          // nothing leaked or destroyed twice
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::container_tests
{

struct TrackedStats
{
    s32 live;
    u32 constructions;
    u32 copies;
    u32 moves;
    u32 errors; // Destroyed twice, or used after destruction.
};

// Not trivially copyable or destructible, so the containers take their element-by-element paths.
class Tracked final
{
public:
    static constexpr s32 kMovedFrom = -1;

    static TrackedStats& stats()
    {
        static TrackedStats s_stats{};
        return s_stats;
    }

    static void reset_stats() { stats() = TrackedStats{}; }

    Tracked()
        : Tracked{ 0 }
    {
    }

    Tracked(s32 value)
        : m_value{ value }
        , m_magic{ kAlive }
    {
        ++stats().live;
        ++stats().constructions;
    }

    Tracked(const Tracked& other)
        : m_value{ other.value() }
        , m_magic{ kAlive }
    {
        ++stats().live;
        ++stats().constructions;
        ++stats().copies;
    }

    Tracked(Tracked&& other)
        : m_value{ other.value() }
        , m_magic{ kAlive }
    {
        other.m_value = kMovedFrom;
        ++stats().live;
        ++stats().constructions;
        ++stats().moves;
    }

    Tracked& operator=(const Tracked& other)
    {
        check_alive();
        m_value = other.value();
        ++stats().copies;
        return *this;
    }

    Tracked& operator=(Tracked&& other)
    {
        check_alive();
        m_value = other.value();
        other.m_value = kMovedFrom;
        ++stats().moves;
        return *this;
    }

    ~Tracked()
    {
        if (m_magic == kAlive)
        {
            --stats().live;
        }
        else
        {
            ++stats().errors;
        }

        // Volatile: a store into an object that is ending its life is otherwise dead to the optimizer.
        *static_cast<volatile u32*>(&m_magic) = kDead;
    }

    s32 value() const
    {
        check_alive();
        return m_value;
    }

    bool operator==(const Tracked& other) const { return value() == other.value(); }

private:
    static constexpr u32 kAlive = 0xA11CE5EDu;
    static constexpr u32 kDead = 0xDEADDEADu;

    void check_alive() const
    {
        if (m_magic != kAlive)
        {
            ++stats().errors;
        }
    }

    s32 m_value;
    u32 m_magic;
};

// xorshift32: the same sequence on every platform for a given seed.
class Random final
{
public:
    explicit Random(u32 seed)
        : m_state{ seed != 0 ? seed : 1 }
    {
    }

    u32 next()
    {
        m_state ^= m_state << 13;
        m_state ^= m_state >> 17;
        m_state ^= m_state << 5;
        return m_state;
    }

    // Uniform enough in [0, bound) for tests.
    u32 below(u32 bound) { return next() % bound; }

private:
    u32 m_state;
};

} // namespace ember::container_tests

// Every Tracked constructed since reset_stats() has been destroyed exactly once, and none was used
// after destruction.
#define EMBER_CHECK_TRACKED_CLEAN()                                            \
    do                                                                         \
    {                                                                          \
        EMBER_CHECK_EQ(::ember::container_tests::Tracked::stats().live, 0);    \
        EMBER_CHECK_EQ(::ember::container_tests::Tracked::stats().errors, 0u); \
    } while (0)
