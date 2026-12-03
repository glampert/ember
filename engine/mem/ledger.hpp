// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: ledger.hpp
// Brief: Heap statistics: the ledgers (exact backing bytes and counts; tracking builds add
//        requested bytes and one ledger per tag) and the arena's tier statistics.
//
// Keep three numbers apart (memory.md): tagged ledgers, arena commitment, and the ELF's fixed
// PT_LOAD. C library allocations (PS2: malloc and friends) have their own ledger, outside the
// tagged total, because newlib keeps stdio buffers across shutdown.
// ================================================================================================
#pragma once

#include "ember/engine/mem/tag.hpp"

namespace ember::mem
{

// Without tracking (Profile, Release) requested bytes are the backing bytes.
struct Stats
{
    usize requested_bytes;
    usize backing_bytes;
    usize count;
    usize peak_requested_bytes;
    usize peak_backing_bytes;
};

struct ArenaStats
{
    bool available; // false before the arena exists (PC before enter_main) and in ASan builds
    usize arena_bytes;
    usize committed_bytes; // the arena less the gap between the tiers
    usize peak_committed_bytes;
    usize used_bytes; // live backing, tagged and C library
    usize gap_bytes;
    usize small_pages;
    usize small_free_pages;
    usize small_borrowed_pages;
    usize large_free_bytes;
    usize largest_free_block;
    usize metadata_bytes; // tracking builds: the small pages' shadow arrays
};

Stats total_stats();      // every tagged allocation, every build
Stats tag_stats(Tag tag); // tracking builds; zeros otherwise
Stats libc_stats();       // PS2: the C library's allocations; zeros on PC
ArenaStats arena_stats();
EMBER_COLD_FN void reset_peaks();

// The live part of every ledger (no peaks), to compare a moment against a baseline: tests check
// that each one leaves the ledgers as it found them, and full shutdown returns to the start.
struct LedgerSnapshot
{
    Stats total;
    Stats tags[kTagCount]; // zeros without tracking
};

LedgerSnapshot ledger_snapshot();

// True when every live count and byte total matches. Otherwise `changed` is the first tag whose
// ledger differs (kInvalidTag when only the total differs, as in builds without tracking).
bool ledgers_equal(const LedgerSnapshot& before, const LedgerSnapshot& after, Tag* changed);

// Logs the total and every live tag (tracking builds) on the mem channel.
EMBER_COLD_FN void log_ledgers(const char* title);

namespace detail
{

// Owned by the process heap (engine/mem/heap.cpp and the platform files); not thread-safe.
class Ledger final
{
public:
    constexpr Ledger() = default;

    void add(Tag tag, usize requested, usize backing);
    void remove(Tag tag, usize requested, usize backing);
    void add_libc(usize requested, usize backing);
    void remove_libc(usize requested, usize backing);

    const Stats& total() const { return m_total; }
    const Stats& libc() const { return m_libc; }
    Stats tag(Tag tag) const;

    void reset_peaks();

private:
    Stats m_total = {};
    Stats m_libc = {};

#if EMBER_ENABLE_MEM_TRACKING
    Stats m_tags[kTagCount] = {};
#endif // EMBER_ENABLE_MEM_TRACKING
};

Ledger& ledger();

} // namespace detail
} // namespace ember::mem
