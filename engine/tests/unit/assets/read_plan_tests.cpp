// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: read_plan_tests.cpp
// Brief: The asset manager's read planner (assets/read_plan.hpp): neighbours gathered within the
//        span, gap and piece limits, packages kept apart, the most urgent priority, a full output.
// ================================================================================================

#include "ember/engine/assets/read_plan.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;
using namespace ember::assets;
using sys::fs::Priority;

namespace
{

constexpr u32 kSector = 2048;

ReadCandidate at(u32 package, u64 offset, u32 bytes, u32 request, Priority priority = Priority::Normal)
{
    return ReadCandidate{ package, offset, bytes, priority, request };
}

} // namespace

EMBER_TEST(ReadPlan, GathersNeighboursInFileOrder)
{
    // Queued out of order: the plan sorts them by offset.
    ReadCandidate candidates[] = { at(1, 2 * kSector, 100, 30), at(1, 0, kSector, 10), at(1, kSector, 900, 20) };
    ReadGroup groups[4];

    EMBER_REQUIRE(plan_reads(candidates, groups) == 1);
    EMBER_CHECK_EQ(groups[0].first, 0u);
    EMBER_CHECK_EQ(groups[0].count, 3u);
    EMBER_CHECK_EQ(candidates[0].request, 10u);
    EMBER_CHECK_EQ(candidates[1].request, 20u);
    EMBER_CHECK_EQ(candidates[2].request, 30u);
}

EMBER_TEST(ReadPlan, TakesTheMostUrgentPriority)
{
    ReadCandidate candidates[] = { at(1, 0, 100, 1, Priority::Low), at(1, kSector, 100, 2, Priority::High),
                                   at(1, 2 * kSector, 100, 3, Priority::Normal) };
    ReadGroup groups[2];

    EMBER_REQUIRE(plan_reads(candidates, groups) == 1);
    EMBER_CHECK(groups[0].priority == Priority::High);
}

EMBER_TEST(ReadPlan, SplitsAtAGapOverTheLimit)
{
    // 16 KiB between the first's end and the second's start joins; one byte more does not.
    ReadCandidate joined[] = { at(1, 0, 100, 1), at(1, 100 + kMaxGatherGapBytes, 100, 2) };
    ReadCandidate split[] = { at(1, 0, 100, 1), at(1, 100 + kMaxGatherGapBytes + 1, 100, 2) };
    ReadGroup groups[2];

    EMBER_CHECK_EQ(plan_reads(joined, groups), 1u);
    EMBER_CHECK_EQ(plan_reads(split, groups), 2u);
}

EMBER_TEST(ReadPlan, SplitsAtTheSpanLimit)
{
    // Contiguous entries until the span would pass 128 KiB.
    constexpr u32 kPiece = 40 * 1024;
    ReadCandidate candidates[] = { at(1, 0, kPiece, 1), at(1, kPiece, kPiece, 2), at(1, 2 * kPiece, kPiece, 3),
                                   at(1, 3 * kPiece, kPiece, 4) };
    ReadGroup groups[4];

    EMBER_REQUIRE(plan_reads(candidates, groups) == 2);
    EMBER_CHECK_EQ(groups[0].count, 3u); // 120 KiB
    EMBER_CHECK_EQ(groups[1].first, 3u);
    EMBER_CHECK_EQ(groups[1].count, 1u);

    // One entry larger than the span is read alone.
    ReadCandidate large[] = { at(1, 0, 200 * 1024, 1), at(1, 200 * 1024, 100, 2) };
    EMBER_CHECK_EQ(plan_reads(large, groups), 2u);
}

EMBER_TEST(ReadPlan, SplitsAtThePieceLimit)
{
    ReadCandidate candidates[kMaxGatherPieces + 1];
    for (u32 i = 0; i < kMaxGatherPieces + 1; ++i)
    {
        candidates[i] = at(1, static_cast<u64>(i) * kSector, 100, i);
    }
    ReadGroup groups[4];

    EMBER_REQUIRE(plan_reads(candidates, groups) == 2);
    EMBER_CHECK_EQ(groups[0].count, kMaxGatherPieces);
    EMBER_CHECK_EQ(groups[1].count, 1u);
}

EMBER_TEST(ReadPlan, KeepsPackagesApart)
{
    ReadCandidate candidates[] = { at(2, 0, 100, 1), at(1, kSector, 100, 2), at(1, 0, 100, 3) };
    ReadGroup groups[4];

    EMBER_REQUIRE(plan_reads(candidates, groups) == 2);
    EMBER_CHECK_EQ(groups[0].count, 2u); // package 1's two entries
    EMBER_CHECK_EQ(candidates[groups[1].first].package, 2u);
}

EMBER_TEST(ReadPlan, LeavesWhatDoesNotFitForLater)
{
    ReadCandidate candidates[] = { at(1, 0, 100, 1), at(2, 0, 100, 2), at(3, 0, 100, 3) };
    ReadGroup groups[2];

    EMBER_CHECK_EQ(plan_reads(candidates, groups), 2u);
    EMBER_CHECK_EQ(plan_reads(std::span<ReadCandidate>{}, groups), 0u);
}
