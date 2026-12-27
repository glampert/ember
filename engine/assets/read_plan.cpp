// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: read_plan.cpp
// Brief: The asset manager's read planner (read_plan.hpp).
// ================================================================================================

#include "ember/engine/assets/read_plan.hpp"

#include "ember/engine/assert.hpp"

#include <algorithm>

namespace ember::assets
{

namespace
{

// Priorities are ordered most urgent first (Critical = 0).
sys::fs::Priority more_urgent(sys::fs::Priority a, sys::fs::Priority b)
{
    return static_cast<u8>(a) < static_cast<u8>(b) ? a : b;
}

// Whether `next` can join the group that starts at `first` and ends (so far) at `end`.
bool joins(const ReadCandidate& first, u64 end, u32 count, const ReadCandidate& next)
{
    if (next.package != first.package || count >= kMaxGatherPieces)
    {
        return false;
    }

    EMBER_ASSERT_MSG(next.offset >= end, "assets: two queued reads overlap (an entry queued twice)");

    const u64 gap = next.offset - end;
    const u64 span = next.offset + next.bytes - first.offset;
    return gap <= kMaxGatherGapBytes && span <= kMaxGatherSpanBytes;
}

} // namespace

u32 plan_reads(std::span<ReadCandidate> candidates, std::span<ReadGroup> out)
{
    std::sort(candidates.begin(), candidates.end(), [](const ReadCandidate& a, const ReadCandidate& b)
              { return a.package != b.package ? a.package < b.package : a.offset < b.offset; });

    u32 groups = 0;
    u32 index = 0;
    const u32 total = static_cast<u32>(candidates.size());

    while (index < total && groups < out.size())
    {
        const ReadCandidate& first = candidates[index];
        ReadGroup group{ index, 1, first.priority };
        u64 end = first.offset + first.bytes;

        while (index + group.count < total && joins(first, end, group.count, candidates[index + group.count]))
        {
            const ReadCandidate& next = candidates[index + group.count];
            end = next.offset + next.bytes;
            group.priority = more_urgent(group.priority, next.priority);
            ++group.count;
        }

        out[groups] = group;
        ++groups;
        index += group.count;
    }

    return groups;
}

} // namespace ember::assets
