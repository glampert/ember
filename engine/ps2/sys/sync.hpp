// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: sync.hpp
// Brief: EE memory ordering and D-cache coherency (PS2 only).
//
// sync_l() waits until every earlier load and store has completed, as `sync.l` does, and is a
// compiler barrier too ("memory" clobber). Use it where a store must land before something else
// sees memory: before kicking a DMA that reads what the EE just wrote (the scratchpad before a
// fromSPR drain), or before setting a flag an interrupt handler reads (the pipelined flip's DISPFB
// values before flip_pending).
//
// write_back() writes the D-cache's dirty lines over a span to memory (ps2sdk's SyncDCache): before
// a DMA reads what the EE wrote through the cache, and before a DMA writes memory the EE wrote, so
// a dirty line cannot later land over the DMA'd bytes. invalidate_dcache() drops the cache's lines
// over a span without writing them (InvalidDCache): after a DMA wrote memory the EE will read.
// Both work on whole 64-byte lines, so a span that shares a line with other data affects that
// data too: DMA buffers are alignas(64) and sized in whole lines (ps2-platform.md).
//
//   sys::write_back(code);                    // std::span<const Qword>
//   sys::write_back(std::span{ s_buffer });   // an array
//   dma::receive_vif1(target);
//   sys::invalidate_dcache(target);
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

#include <cstddef>
#include <span>

namespace ember::sys
{

EMBER_FORCEINLINE void sync_l()
{
    asm volatile("sync.l" ::: "memory");
}

namespace detail
{

void write_back_bytes(const void* data, usize bytes);
void invalidate_dcache_bytes(const void* data, usize bytes);

} // namespace detail

template<typename T, std::size_t Extent>
EMBER_FORCEINLINE void write_back(std::span<T, Extent> data)
{
    detail::write_back_bytes(data.data(), data.size_bytes());
}

template<typename T, std::size_t Extent>
EMBER_FORCEINLINE void invalidate_dcache(std::span<T, Extent> data)
{
    detail::invalidate_dcache_bytes(data.data(), data.size_bytes());
}

} // namespace ember::sys
