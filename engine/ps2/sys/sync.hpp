// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: sync.hpp
// Brief: EE memory ordering (PS2 only): sync_l() waits until every earlier load and store has
//        completed, as `sync.l` does, and is a compiler barrier too ("memory" clobber).
//
// Use it where a store must land before something else sees memory: before kicking a DMA that
// reads what the EE just wrote (the scratchpad before a fromSPR drain), or before setting a flag an
// interrupt handler reads (the pipelined flip's DISPFB values before flip_pending).
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::sys
{

EMBER_FORCEINLINE void sync_l()
{
    asm volatile("sync.l" ::: "memory");
}

} // namespace ember::sys
