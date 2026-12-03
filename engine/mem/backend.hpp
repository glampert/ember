// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: backend.hpp
// Brief: Engine-internal: the platform heap behind mem::alloc/free. engine/mem/heap.cpp does the
//        gating, ledgers and failure reports; the platform files own the memory:
//
//   engine/ps2/mem/heap.cpp  the Allocator over sbrk's whole range (_ps2sdk_memory_init), libc
//                            and operator new/delete overrides, boot data, stack paint
//   engine/pc/mem/heap.cpp   the Allocator over one reserved arena; ASan builds use malloc with a
//                            poisoned guard instead (D-33)
// ================================================================================================
#pragma once

#include "ember/engine/mem/allocator.hpp"

namespace ember::mem::detail
{

// Null when there is no room. `backing` receives the bytes the allocation occupies.
void* backend_alloc(usize bytes, usize alignment, u8 tag, usize* backing);
Released backend_free(void* pointer);

// False when there is no arena (PC before enter_main, ASan builds).
bool backend_tier_stats(TierStats* stats);

// Platform part of mem::enter_main(): PC reserves the arena, PS2 paints the stack.
EMBER_COLD_FN void backend_enter_main();

// The arena's size and the boot data it holds, for enter_main's log line.
usize backend_arena_bytes();
usize backend_held_bytes();

} // namespace ember::mem::detail
