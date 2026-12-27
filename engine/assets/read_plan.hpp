// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: read_plan.hpp
// Brief: How the asset manager turns its queued entries into reads (streaming.md §3, D-68):
//        entries of one package that lie close together become one gathered read, the rest are
//        read alone. A pure function, so the policy is tested on the host without a loader.
//
// Hardware is latency-bound: a read costs about 33 ms on USB and 12 ms on HDD before its first
// byte (doom3-bfg-ps2), so reading neighbours together, and the bytes between them, is cheaper
// than seeking to each. The limits keep one gather from holding the loader for long, and the
// bytes it reads and drops between pieces few.
// ================================================================================================
#pragma once

#include "ember/engine/sys/fs.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::assets
{

// A gathered read spans at most this much of the file, first piece's start to last piece's end.
constexpr u32 kMaxGatherSpanBytes = 128 * 1024;
// ... with at most this much between one piece's end and the next one's start.
constexpr u32 kMaxGatherGapBytes = 16 * 1024;
// ... and at most this many pieces (the manager keeps each read's pieces while it is in flight).
constexpr u32 kMaxGatherPieces = 16;

// An entry waiting for its read.
struct ReadCandidate
{
    u32 package = 0; // entries of different packages are never read together
    u64 offset = 0;  // in the package file
    u32 bytes = 0;
    sys::fs::Priority priority = sys::fs::Priority::Normal;
    u32 request = 0; // the caller's: which entry this is
};

// A run of candidates, after plan_reads sorted them: [first, first + count).
struct ReadGroup
{
    u32 first = 0;
    u32 count = 0;
    sys::fs::Priority priority = sys::fs::Priority::Normal; // the group's most urgent
};

// Sorts `candidates` by package and offset, then splits them into groups within the limits, and
// writes the groups to `out` in that order. Returns how many it wrote: when `out` fills, the
// candidates after the last group are left for a later plan. Overlapping candidates (one entry
// twice) are a caller error: an assert.
u32 plan_reads(std::span<ReadCandidate> candidates, std::span<ReadGroup> out);

} // namespace ember::assets
