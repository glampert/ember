// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: channel.hpp
// Brief: DMA kicks and waits on the graphics channels (PS2 only), in place of libdma: the Dn_
//        registers written directly (EE User's Manual, DMAC chapter).
//
// - VIF1 (channel 1) runs chains with TTE set, so a tag's upper half reaches the VIF as VIFcodes,
//   and receives VRAM readbacks (DIR 0).
// - The GIF (channel 2) runs PATH3 packets: normal transfers and chains without TTE.
//
// Each send writes back the memory it is handed from the D-cache: a normal transfer's data, a
// chain's tags. Data a chain REFs is the caller's to write back first (ps2-platform.md). SIF
// channels 5 to 7 belong to the IOP RPC layer and are never touched.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

#include <span>

namespace ember::gfx::dma
{

enum class Channel : u8
{
    Vif1 = 1,
    Gif = 2,
};

// A normal transfer of `data` (qword aligned) into the channel.
void send_normal(Channel channel, std::span<const Qword> data);

// A source chain from `chain`'s first tag; `chain` is the tag buffer, written back before the kick.
void send_chain(Channel channel, std::span<const Qword> chain);

// A source chain in memory the EE never wrote through the D-cache (a DisplayList ring, filled by
// the fromSPR DMA): nothing is written back.
void send_chain_from_ring(Channel channel, const Qword* first_tag);

// A normal transfer from VIF1 into `data` (64-byte aligned, whole 64-byte lines): VRAM readback.
// The caller turns VIF1 and the GS bus around first (gs::Device::capture).
void receive_vif1(std::span<Qword> data);

bool busy(Channel channel);

// Waits for the channel's transfer to end (wait.hpp: a stall dump after a second with
// EMBER_ENABLE_GPU_DUMP). `what` names the transfer for the dump.
void wait(Channel channel, const char* what);

} // namespace ember::gfx::dma
