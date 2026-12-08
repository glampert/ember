// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: memory_card_tracker_tests.cpp
// Brief: The slot state machine (engine/sys/fs/memory_card_tracker.hpp) over scripted mcGetInfo
//        answers: what only a console with cards being swapped would otherwise show.
// ================================================================================================

#include "ember/engine/sys/fs/memory_card_tracker.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;
using namespace ember::sys::fs;
using namespace ember::sys::fs::detail;

namespace
{

constexpr s32 kPs2 = 2;
constexpr s32 kPs1 = 1;
constexpr s32 kNoCard = -11;

struct Answer
{
    s32 result;
    s32 type;
    s32 free_clusters;
};

// One probe the way both backends run it: until Done, at most kMemoryCardProbeAttempts answers.
// Answers past the script's end repeat its last one.
MemoryCardInfo probe(MemoryCardTracker& tracker, std::initializer_list<Answer> script)
{
    const Answer* answer = script.begin();
    for (u32 attempt = 0; attempt < kMemoryCardProbeAttempts; ++attempt)
    {
        if (card_tracker_apply(tracker, answer->result, answer->type, answer->free_clusters) ==
            MemoryCardProbeStep::Done)
        {
            return card_tracker_info(tracker, MemoryCardPort::Port1);
        }
        if (answer + 1 != script.end())
        {
            ++answer;
        }
    }

    card_tracker_unsettled(tracker);
    return card_tracker_info(tracker, MemoryCardPort::Port1);
}

} // namespace

EMBER_TEST(MemoryCardTracker, NewCardSettlesAfterChangedCard)
{
    MemoryCardTracker tracker;
    const MemoryCardInfo info = probe(tracker, { { -1, kPs2, 0 }, { 0, kPs2, 7000 } });
    EMBER_CHECK(info.state == MemoryCardState::Ready);
    EMBER_CHECK(info.port == MemoryCardPort::Port1);
    EMBER_CHECK_EQ(info.free_bytes, 7000u * 1024u);
    EMBER_CHECK_EQ(info.generation, 1u);

    // The same card again: no change.
    const MemoryCardInfo again = probe(tracker, { { 0, kPs2, 6990 } });
    EMBER_CHECK(again.state == MemoryCardState::Ready);
    EMBER_CHECK_EQ(again.generation, 1u);
    EMBER_CHECK_EQ(again.free_bytes, 6990u * 1024u);
}

EMBER_TEST(MemoryCardTracker, ChangedCardThatNeverSettlesIsAnError)
{
    MemoryCardTracker tracker;
    const MemoryCardInfo info = probe(tracker, { { -1, kPs2, 8000 } });
    EMBER_CHECK(info.state == MemoryCardState::Error);
    EMBER_CHECK_EQ(info.free_bytes, 0u);
    EMBER_CHECK(info.generation >= 1u);
}

EMBER_TEST(MemoryCardTracker, FirstZeroIsANewCard)
{
    // A card already in the slot before the drivers started: PCSX2 answers 0 at once.
    MemoryCardTracker tracker;
    const MemoryCardInfo info = probe(tracker, { { 0, kPs2, 7996 } });
    EMBER_CHECK(info.state == MemoryCardState::Ready);
    EMBER_CHECK_EQ(info.generation, 1u);
}

EMBER_TEST(MemoryCardTracker, UnformattedIsLatchedUntilFormatted)
{
    MemoryCardTracker tracker;
    MemoryCardInfo info = probe(tracker, { { -2, kPs2, 0 } });
    EMBER_CHECK(info.state == MemoryCardState::Unformatted);
    EMBER_CHECK_EQ(info.generation, 1u);

    // libmc reports -2 once: later answers on the same card are 0 (or -2 again with PCSX2's MCMAN).
    info = probe(tracker, { { 0, kPs2, 0 } });
    EMBER_CHECK(info.state == MemoryCardState::Unformatted);
    info = probe(tracker, { { -2, kPs2, 0 } });
    EMBER_CHECK(info.state == MemoryCardState::Unformatted);
    EMBER_CHECK_EQ(info.generation, 1u);
    EMBER_CHECK_EQ(info.free_bytes, 0u);

    card_tracker_formatted(tracker);
    info = probe(tracker, { { 0, kPs2, 8000 } });
    EMBER_CHECK(info.state == MemoryCardState::Ready);
    EMBER_CHECK_EQ(info.generation, 2u);
    EMBER_CHECK_EQ(info.free_bytes, 8000u * 1024u);
}

EMBER_TEST(MemoryCardTracker, UnformattedCardWithoutAType)
{
    MemoryCardTracker tracker;
    EMBER_CHECK(probe(tracker, { { -2, 0, 0 } }).state == MemoryCardState::Unformatted);
}

EMBER_TEST(MemoryCardTracker, OtherCardsAreNotPs2Cards)
{
    MemoryCardTracker tracker;
    EMBER_CHECK(probe(tracker, { { -1, kPs1, 0 }, { 0, kPs1, 0 } }).state == MemoryCardState::NotPs2Card);
    EMBER_CHECK_EQ(card_tracker_info(tracker, MemoryCardPort::Port0).free_bytes, 0u);
}

EMBER_TEST(MemoryCardTracker, PullingAndInsertingChangesTheGeneration)
{
    MemoryCardTracker tracker;
    EMBER_CHECK(probe(tracker, { { kNoCard, 0, 0 } }).state == MemoryCardState::NoCard);
    EMBER_CHECK_EQ(tracker.generation, 0u); // nothing was there, nothing changed

    probe(tracker, { { -1, kPs2, 0 }, { 0, kPs2, 100 } });
    EMBER_CHECK_EQ(tracker.generation, 1u);

    // Pulled: one change, however many times it is probed empty.
    EMBER_CHECK(probe(tracker, { { kNoCard, 0, 0 } }).state == MemoryCardState::NoCard);
    EMBER_CHECK(probe(tracker, { { -12, 0, 0 } }).state == MemoryCardState::NoCard);
    EMBER_CHECK_EQ(tracker.generation, 2u);

    // Another card (or the same one) goes in.
    const MemoryCardInfo info = probe(tracker, { { -1, kPs2, 0 }, { 0, kPs2, 50 } });
    EMBER_CHECK(info.state == MemoryCardState::Ready);
    EMBER_CHECK_EQ(info.generation, 3u);

    // Swapped between two probes without an empty answer in between: -1 still says so.
    EMBER_CHECK_EQ(probe(tracker, { { -1, kPs2, 0 }, { 0, kPs2, 50 } }).generation, 4u);
}

EMBER_TEST(MemoryCardTracker, ZeroWithNoTypeIsNoCard)
{
    MemoryCardTracker tracker;
    probe(tracker, { { 0, kPs2, 10 } });
    EMBER_CHECK(probe(tracker, { { 0, 0, 0 } }).state == MemoryCardState::NoCard);
}

EMBER_TEST(MemoryCardTracker, OtherErrorsKeepTheCard)
{
    MemoryCardTracker tracker;
    probe(tracker, { { 0, kPs2, 10 } });
    const MemoryCardInfo info = probe(tracker, { { -5, kPs2, 0 } });
    EMBER_CHECK(info.state == MemoryCardState::Error);
    EMBER_CHECK_EQ(info.generation, 1u);
    EMBER_CHECK_EQ(info.last_result, -5);
}

EMBER_TEST(MemoryCardTracker, FileCost)
{
    EMBER_CHECK_EQ(memory_card_file_cost(0), 1024u);
    EMBER_CHECK_EQ(memory_card_file_cost(1), 2048u);
    EMBER_CHECK_EQ(memory_card_file_cost(1024), 2048u);
    EMBER_CHECK_EQ(memory_card_file_cost(1025), 3072u);
}
