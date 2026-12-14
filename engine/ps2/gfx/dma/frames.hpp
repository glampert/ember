// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: frames.hpp
// Brief: dma::Frames (PS2 only, rendering.md §1.2): the display list over the scratchpad, two
//        chain rings, kicks, fences and the waits on them.
//
//   frames.begin_frame();                 // the other ring
//   DisplayList& list = frames.list();    ... commands ...
//   frames.kick();                        // waits for the chain in flight, runs the before-send
//                                         // action, sends this one on VIF1
//   frames.set_before_send(show, user);   // e.g. present this frame once it has drawn
//
// The EE builds frame N+1 while VIF1, VU1 and the GS run frame N: the ring N+1 is built into was
// last used by N-1, which N's kick waited for. A kick waits for the chain in flight (VIF1's DMA,
// then the GS's FINISH, which every chain ends with) through dma::wait and gs::wait_finish, so a
// stall dumps the path (D-52) with the trail walking the chain that was kicked.
//
// Ported from doom3-bfg-ps2: src/ps2/renderer/dma.{h,cpp} (docs/reuse.md).
// ================================================================================================
#pragma once

#include "ember/engine/mem/mem.hpp"
#include "ember/engine/ps2/gfx/dma/display_list.hpp"
#include "ember/engine/ps2/gfx/dma/fence.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::gfx::dma
{

struct FrameStats
{
    u32 kicks = 0;
    u32 spr_drains = 0;
    u32 ring_restarts = 0;
    u32 ring_bytes = 0;      // the chain this frame built
    u32 gpu_wait_cycles = 0; // EE cycles waiting for a chain in flight
};

class Frames final
{
public:
    Frames() = default;
    Frames(const Frames&) = delete;
    Frames& operator=(const Frames&) = delete;
    ~Frames(); // asserts shutdown() ran

    // Two rings of `ring_bytes` (whole 64-byte units) in Tag::DisplayList.
    bool init(u32 ring_bytes);
    void shutdown(); // waits for the chain in flight
    bool initialized() const { return m_rings[0] != nullptr; }

    // The other ring: free, since the last kick waited for the chain before it.
    void begin_frame();
    DisplayList& list() { return m_list; }

    // Sends what the list holds (nothing if it holds nothing): waits for the chain in flight, runs
    // the before-send action, closes the list and kicks the chain on VIF1.
    void kick();

    // Waits for the chain in flight, if any.
    void wait_idle();

    // Run once, in the next kick that sends a chain, after the chain before it has finished and
    // before the new one starts: a pipelined present (the next chain draws over the buffer it
    // takes off the screen). Null cancels it. run_before_send() runs a pending one now.
    void set_before_send(void (*action)(void*), void* user);
    void run_before_send();

    Fence open_fence() const { return m_fences.open(); }
    bool fence_done(Fence fence) const { return m_fences.done(fence); }
    bool in_flight() const { return m_fences.in_flight(); }

    // This frame's numbers, reset by begin_frame; the run's peak ring use.
    const FrameStats& stats() const { return m_stats; }
    u32 peak_ring_bytes() const { return m_list.counters().peak_ring_bytes; }
    u32 total_ring_restarts() const { return m_total_restarts; }

private:
    static void restart_ring(void* user);

    mem::UniquePtr<Qword[]> m_rings[2];
    ChainRing m_chain_rings[2];
    u32 m_ring = 0;

    DisplayList m_list;
    FenceCounter m_fences;
    FrameStats m_stats;
    u32 m_total_restarts = 0;
    bool m_restart_logged = false;

    void (*m_before_send)(void*) = nullptr;
    void* m_before_send_user = nullptr;
};

// The scratchpad (16 KiB at 0x70000000) and the fromSPR drain into main RAM, for a DisplayList:
// what Frames uses, and what the unit tests build a chain through on the console.
std::span<Qword> scratchpad();
DrainHook scratchpad_drain();

} // namespace ember::gfx::dma
