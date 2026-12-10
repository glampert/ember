// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: ledger.cpp
// Brief: The process heap's ledgers and the statistics API.
//
// Derived from doom3-bfg-ps2: src/ps2/system/heap.cpp (Ledger).
// ================================================================================================

#include "ember/engine/mem/ledger.hpp"
#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/backend.hpp"

namespace ember::mem
{
namespace
{

// Constant-initialized: ready before any constructor, with no destructor to run.
constinit static detail::Ledger s_ledger;

void add_to(Stats* stats, usize requested, usize backing)
{
    stats->requested_bytes += requested;
    stats->backing_bytes += backing;
    ++stats->count;

    if (stats->requested_bytes > stats->peak_requested_bytes)
    {
        stats->peak_requested_bytes = stats->requested_bytes;
    }

    if (stats->backing_bytes > stats->peak_backing_bytes)
    {
        stats->peak_backing_bytes = stats->backing_bytes;
    }
}

void remove_from(Stats* stats, usize requested, usize backing)
{
    EMBER_ASSERT_MSG(stats->requested_bytes >= requested && stats->backing_bytes >= backing && stats->count != 0,
                     "heap ledger underflow");

    stats->requested_bytes -= requested;
    stats->backing_bytes -= backing;
    --stats->count;
}

void reset_peak(Stats* stats)
{
    stats->peak_requested_bytes = stats->requested_bytes;
    stats->peak_backing_bytes = stats->backing_bytes;
}

bool live_equal(const Stats& a, const Stats& b)
{
    return a.requested_bytes == b.requested_bytes && a.backing_bytes == b.backing_bytes && a.count == b.count;
}

} // namespace

const char* tag_name(Tag tag)
{
    switch (tag)
    {
    case Tag::Untagged: return "Untagged";
    case Tag::Core: return "Core";
    case Tag::Containers: return "Containers";
    case Tag::Fs: return "Fs";
    case Tag::Save: return "Save";
    case Tag::Input: return "Input";
    case Tag::Assets: return "Assets";
    case Tag::Streaming: return "Streaming";
    case Tag::Renderer: return "Renderer";
    case Tag::DisplayList: return "DisplayList";
    case Tag::Textures: return "Textures";
    case Tag::Models: return "Models";
    case Tag::Animation: return "Animation";
    case Tag::Audio: return "Audio";
    case Tag::Video: return "Video";
    case Tag::World: return "World";
    case Tag::Physics: return "Physics";
    case Tag::Net: return "Net";
    case Tag::Debug: return "Debug";
    case Tag::ImGui: return "ImGui";
    case Tag::Tests: return "Tests";
    case Tag::Game: return "Game";
    case Tag::Count: break;
    }
    return "?";
}

namespace detail
{

void Ledger::add(Tag tag, usize requested, usize backing)
{
    add_to(&m_total, requested, backing);

#if EMBER_ENABLE_MEM_TRACKING
    add_to(&m_tags[static_cast<u32>(tag)], requested, backing);
#else  // EMBER_ENABLE_MEM_TRACKING
    static_cast<void>(tag);
#endif // EMBER_ENABLE_MEM_TRACKING
}

void Ledger::remove(Tag tag, usize requested, usize backing)
{
    remove_from(&m_total, requested, backing);

#if EMBER_ENABLE_MEM_TRACKING
    remove_from(&m_tags[static_cast<u32>(tag)], requested, backing);
#else  // EMBER_ENABLE_MEM_TRACKING
    static_cast<void>(tag);
#endif // EMBER_ENABLE_MEM_TRACKING
}

void Ledger::add_libc(usize requested, usize backing)
{
    add_to(&m_libc, requested, backing);
}

void Ledger::remove_libc(usize requested, usize backing)
{
    remove_from(&m_libc, requested, backing);
}

Stats Ledger::tag([[maybe_unused]] Tag tag) const
{
#if EMBER_ENABLE_MEM_TRACKING
    return tag < Tag::Count ? m_tags[static_cast<u32>(tag)] : Stats{};
#else  // EMBER_ENABLE_MEM_TRACKING
    return Stats{};
#endif // EMBER_ENABLE_MEM_TRACKING
}

void Ledger::reset_peaks()
{
    reset_peak(&m_total);
    reset_peak(&m_libc);

#if EMBER_ENABLE_MEM_TRACKING
    for (Stats& stats : m_tags)
    {
        reset_peak(&stats);
    }
#endif // EMBER_ENABLE_MEM_TRACKING
}

Ledger& ledger()
{
    return s_ledger;
}

} // namespace detail

Stats total_stats()
{
    return s_ledger.total();
}

Stats tag_stats(Tag tag)
{
    return s_ledger.tag(tag);
}

Stats libc_stats()
{
    return s_ledger.libc();
}

ArenaStats arena_stats()
{
    ArenaStats stats{};
    TierStats tiers{};

    stats.used_bytes = s_ledger.total().backing_bytes + s_ledger.libc().backing_bytes;

    if (!detail::backend_tier_stats(&tiers))
    {
        return stats;
    }

    stats.available = true;
    stats.arena_bytes = tiers.arena_bytes;
    stats.committed_bytes = tiers.committed_bytes;
    stats.peak_committed_bytes = tiers.peak_committed_bytes;
    stats.gap_bytes = tiers.gap_bytes;
    stats.small_pages = tiers.small_pages;
    stats.small_free_pages = tiers.small_free_pages;
    stats.small_borrowed_pages = tiers.small_borrowed_pages;
    stats.large_free_bytes = tiers.large_free_bytes;
    stats.largest_free_block = tiers.largest_free_block;
    stats.metadata_bytes = tiers.metadata_bytes;
    return stats;
}

EMBER_COLD_FN void reset_peaks()
{
    s_ledger.reset_peaks();
}

LedgerSnapshot ledger_snapshot()
{
    LedgerSnapshot snapshot{};
    snapshot.total = s_ledger.total();

    for (u32 i = 0; i < kTagCount; ++i)
    {
        snapshot.tags[i] = s_ledger.tag(static_cast<Tag>(i));
    }

    return snapshot;
}

bool ledgers_equal(const LedgerSnapshot& before, const LedgerSnapshot& after, Tag* changed)
{
    for (u32 i = 0; i < kTagCount; ++i)
    {
        if (!live_equal(before.tags[i], after.tags[i]))
        {
            *changed = static_cast<Tag>(i);
            return false;
        }
    }

    if (!live_equal(before.total, after.total))
    {
        *changed = kInvalidTag;
        return false;
    }

    return true;
}

EMBER_COLD_FN void log_ledgers(const char* title)
{
    // Integer formats only: newlib's floating-point conversion allocates.
    const Stats& total = s_ledger.total();
    log::info(log::Channel::Mem, "%s: total requested=%zu backing=%zu count=%zu peak=%zu, libc backing=%zu count=%zu",
              title, total.requested_bytes, total.backing_bytes, total.count, total.peak_backing_bytes,
              s_ledger.libc().backing_bytes, s_ledger.libc().count);

#if EMBER_ENABLE_MEM_TRACKING
    for (u32 i = 0; i < kTagCount; ++i)
    {
        const Stats stats = s_ledger.tag(static_cast<Tag>(i));

        if (stats.count != 0)
        {
            log::info(log::Channel::Mem, "  tag %s: requested=%zu backing=%zu count=%zu peak=%zu",
                      tag_name(static_cast<Tag>(i)), stats.requested_bytes, stats.backing_bytes, stats.count,
                      stats.peak_requested_bytes);
        }
    }
#endif // EMBER_ENABLE_MEM_TRACKING
}

} // namespace ember::mem
