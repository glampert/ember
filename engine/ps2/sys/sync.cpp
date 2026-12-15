// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: sync.cpp
// Brief: The D-cache calls behind sys::write_back and sys::invalidate_dcache, so <kernel.h> stays
//        out of sync.hpp.
// ================================================================================================

#include "ember/engine/ps2/sys/sync.hpp"

#include <kernel.h> // SyncDCache, InvalidDCache

namespace ember::sys::detail
{

void write_back_bytes(const void* data, usize bytes)
{
    // ps2sdk takes mutable pointers, though writing back changes nothing the caller sees.
    u8* const begin = static_cast<u8*>(const_cast<void*>(data));
    SyncDCache(begin, begin + bytes);
}

void invalidate_dcache_bytes(const void* data, usize bytes)
{
    u8* const begin = static_cast<u8*>(const_cast<void*>(data));
    InvalidDCache(begin, begin + bytes);
}

} // namespace ember::sys::detail
