// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: memory_card_tracker.cpp
// Brief: The slot state machine over mcGetInfo answers (memory_card_tracker.hpp), and the
//        platform-independent parts of memory_card.hpp.
// ================================================================================================

#include "ember/engine/sys/fs/memory_card_tracker.hpp"

namespace ember::sys::fs
{
namespace detail
{
namespace
{

constexpr s32 kResultChangedCard = -1;
constexpr s32 kResultNoFormat = -2;
constexpr s32 kResultNoCardBelow = -10; // this and below: no card, or detection failed
constexpr s32 kTypeNoCard = 0;

// The card in the slot may have changed: whoever holds a generation must look again.
void bump(MemoryCardTracker& tracker)
{
    ++tracker.generation;
}

void card_gone(MemoryCardTracker& tracker)
{
    if (tracker.present)
    {
        bump(tracker);
    }

    tracker.present = false;
    tracker.unformatted = false;
    tracker.free_bytes = 0;
    tracker.state = MemoryCardState::NoCard;
}

} // namespace

MemoryCardProbeStep card_tracker_apply(MemoryCardTracker& tracker, s32 result, s32 type, s32 free_clusters)
{
    tracker.last_result = result;

    // An unformatted card's type is not trusted (-2 is the answer that matters), so only 0 and -1
    // read "no card" from the type.
    if (result <= kResultNoCardBelow || (result >= kResultChangedCard && type == kTypeNoCard))
    {
        card_gone(tracker);
        return MemoryCardProbeStep::Done;
    }

    if (result == kResultChangedCard)
    {
        // A formatted card went in (or the first call since mcInit): a new card in any case.
        bump(tracker);
        tracker.present = true;
        tracker.unformatted = false;
        tracker.free_bytes = 0;
        tracker.state = MemoryCardState::Error; // until an answer settles it
        return MemoryCardProbeStep::AskAgain;
    }

    if (result == kResultNoFormat)
    {
        // Reported once per card: a change unless this card was already latched.
        if (!tracker.present || !tracker.unformatted)
        {
            bump(tracker);
        }

        tracker.present = true;
        tracker.unformatted = true;
        tracker.free_bytes = 0;
        const bool other_kind = type != kMemoryCardTypePs2 && type != kTypeNoCard;
        tracker.state = other_kind ? MemoryCardState::NotPs2Card : MemoryCardState::Unformatted;
        return MemoryCardProbeStep::Done;
    }

    if (result < 0)
    {
        // Full device, denied, ...: not an answer about what the slot holds.
        tracker.state = MemoryCardState::Error;
        return MemoryCardProbeStep::Done;
    }

    // 0: the same card as last time. A card seen for the first time is new.
    if (!tracker.present)
    {
        bump(tracker);
        tracker.present = true;
        tracker.unformatted = false;
    }

    if (type != kMemoryCardTypePs2)
    {
        tracker.free_bytes = 0;
        tracker.state = MemoryCardState::NotPs2Card;
    }
    else if (tracker.unformatted)
    {
        tracker.free_bytes = 0;
        tracker.state = MemoryCardState::Unformatted;
    }
    else
    {
        tracker.free_bytes = free_clusters > 0 ? static_cast<u32>(free_clusters) * kMemoryCardClusterBytes : 0;
        tracker.state = MemoryCardState::Ready;
    }

    return MemoryCardProbeStep::Done;
}

void card_tracker_unsettled(MemoryCardTracker& tracker)
{
    tracker.free_bytes = 0;
    tracker.state = MemoryCardState::Error;
}

void card_tracker_formatted(MemoryCardTracker& tracker)
{
    bump(tracker);
    tracker.present = true;
    tracker.unformatted = false;
    tracker.state = MemoryCardState::Ready;
}

void card_tracker_no_driver(MemoryCardTracker& tracker)
{
    tracker.free_bytes = 0;
    tracker.state = MemoryCardState::NoDriver;
}

MemoryCardInfo card_tracker_info(const MemoryCardTracker& tracker, MemoryCardPort port)
{
    MemoryCardInfo info;
    info.port = port;
    info.state = tracker.state;
    info.free_bytes = tracker.state == MemoryCardState::Ready ? tracker.free_bytes : 0;
    info.generation = tracker.generation;
    info.last_result = tracker.last_result;
    return info;
}

} // namespace detail

u32 memory_card_file_cost(u32 bytes)
{
    const u32 clusters = (bytes + kMemoryCardClusterBytes - 1) / kMemoryCardClusterBytes;
    return (clusters + 1) * kMemoryCardClusterBytes;
}

EMBER_COLD_FN const char* memory_card_state_name(MemoryCardState state)
{
    switch (state)
    {
    case MemoryCardState::NoDriver: return "no driver";
    case MemoryCardState::NoCard: return "no card";
    case MemoryCardState::NotPs2Card: return "not a PS2 card";
    case MemoryCardState::Unformatted: return "unformatted";
    case MemoryCardState::Error: return "error";
    case MemoryCardState::Ready: return "ready";
    }
    return "?";
}

const char* memory_card_root(MemoryCardPort port)
{
    return port == MemoryCardPort::Port0 ? "mc0:/" : "mc1:/";
}

const char* memory_card_prefix(MemoryCardPort port)
{
    return port == MemoryCardPort::Port0 ? "mc0/" : "mc1/";
}

} // namespace ember::sys::fs
