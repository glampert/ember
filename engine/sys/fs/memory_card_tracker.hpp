// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: memory_card_tracker.hpp
// Brief: What a slot holds, from libmc's mcGetInfo answers (system.md §3.5). Shared by the PS2's
//        libmc backend and PC's virtual cards, and unit-tested with scripted answers, since only
//        a console with cards being pulled shows most of these transitions. fs-internal.
//
// mcGetInfo's result (libmc.h, libmc-common.h; quake2-ps2 memcard.cpp):
//    0  the same card as last time;
//   -1  a formatted card was inserted since the last call: ask again, the next answer is settled;
//   -2  an unformatted card. libmc reports it once: later calls on the same card return 0, so the
//       tracker remembers it until a format (quake2-ps2 forgot it);
//  <= -10  no card (or detection failed).
// type is the card's kind (2: a PS2 card); free is in 1 KiB clusters, valid from -1 up.
// ================================================================================================
#pragma once

#include "ember/engine/sys/fs/memory_card.hpp"

namespace ember::sys::fs::detail
{

// mcGetInfo calls per probe: a -1 that is still -1 after the retries leaves the state Error,
// never Ready (quake2-ps2 fell through to Ready).
constexpr u32 kMemoryCardProbeAttempts = 4;

constexpr s32 kMemoryCardTypePs2 = 2;

struct MemoryCardTracker
{
    MemoryCardState state = MemoryCardState::NoCard;
    u32 generation = 0;
    u32 free_bytes = 0;
    s32 last_result = 0;
    bool present = false;     // a card was seen in the slot
    bool unformatted = false; // the latched -2
};

enum class MemoryCardProbeStep : u8
{
    Done,
    AskAgain, // a -1: call mcGetInfo again
};

// One mcGetInfo answer.
MemoryCardProbeStep card_tracker_apply(MemoryCardTracker& tracker, s32 result, s32 type, s32 free_clusters);

// The retries ran out on -1: the card did not settle.
void card_tracker_unsettled(MemoryCardTracker& tracker);

// A format succeeded.
void card_tracker_formatted(MemoryCardTracker& tracker);

// The driver is not running.
void card_tracker_no_driver(MemoryCardTracker& tracker);

MemoryCardInfo card_tracker_info(const MemoryCardTracker& tracker, MemoryCardPort port);

} // namespace ember::sys::fs::detail
