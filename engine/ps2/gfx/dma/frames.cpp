// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: frames.cpp
// Brief: The scratchpad and its fromSPR drain, the chain rings, kicks and waits.
//
// Ported from doom3-bfg-ps2: src/ps2/renderer/dma.cpp and dma_list.cpp's drain (docs/reuse.md).
// ================================================================================================

#include "ember/engine/ps2/gfx/dma/frames.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/debug/gpu.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/ps2/gfx/dma/channel.hpp"
#include "ember/engine/ps2/gfx/dma/tag.hpp"
#include "ember/engine/ps2/gfx/gs/device.hpp"
#include "ember/engine/ps2/gfx/wait.hpp"
#include "ember/engine/ps2/sys/sync.hpp"
#include "ember/engine/time/time.hpp"

#include <ee_regs.h> // R_EE_D8_*, R_EE_D_STAT
#include <kernel.h>  // SyncDCache

namespace ember::gfx::dma
{
namespace
{

constexpr u32 kScratchpadAddress = 0x70000000u;
constexpr u32 kScratchpadQwords = 16 * 1024 / 16;
constexpr u32 kScratchpadOffsetMask = 0x3FF0u; // D8_SADR: the byte offset in the scratchpad
constexpr u32 kChcrStart = 1u << 8;
constexpr u32 kFromSprChannel = 8;

// The ring read without the D-cache, for the stall dumps: the EE never wrote it, so a cached read
// could return lines from before the drain.
constexpr usize kUncachedMirror = 0x20000000u;

void drain_start(void* /*user*/, const Qword* half, u32 qwords, Qword* destination)
{
    // The EE's stores into the scratchpad complete before the DMA reads it.
    sys::sync_l();

    *R_EE_D_STAT = 1u << kFromSprChannel; // clears channel 8's status bit
    *R_EE_D8_SADR = (dma_address(half) - kScratchpadAddress) & kScratchpadOffsetMask;
    *R_EE_D8_MADR = dma_address(destination);
    *R_EE_D8_QWC = qwords;
    *R_EE_D8_CHCR = kChcrStart;
}

void drain_wait(void* /*user*/)
{
    wait_until([] { return (*R_EE_D8_CHCR & kChcrStart) == 0; }, "fromSPR DMA (a display-list drain)");
}

std::span<const Qword> uncached(const Qword* begin, const Qword* end)
{
    const auto* const mirror = reinterpret_cast<const Qword*>(reinterpret_cast<usize>(begin) |
                                                              kUncachedMirror); // NOLINT(performance-no-int-to-ptr)
    return { mirror, static_cast<usize>(end - begin) };
}

} // namespace

std::span<Qword> scratchpad()
{
    return { reinterpret_cast<Qword*>(kScratchpadAddress), kScratchpadQwords }; // NOLINT(performance-no-int-to-ptr)
}

DrainHook scratchpad_drain()
{
    DrainHook hook;
    hook.start = &drain_start;
    hook.wait = &drain_wait;
    return hook;
}

// ---- Frames -----------------------------------------------------------------------------------

Frames::~Frames()
{
    EMBER_ASSERT_MSG(!initialized(), "dma::Frames destroyed without shutdown()");
}

bool Frames::init(u32 ring_bytes)
{
    EMBER_VERIFY_MSG(!initialized(), "dma::Frames initialized twice");
    EMBER_VERIFY_MSG(ring_bytes >= 4096 && ring_bytes % 64 == 0, "chain rings of %u bytes", ring_bytes);

    const u32 qwords = ring_bytes / 16;
    for (u32 i = 0; i < 2; ++i)
    {
        m_rings[i] = mem::make_unique<Qword[]>(mem::Tag::DisplayList, qwords, mem::Alignment::Align64);

        // The drain writes the ring behind the D-cache: no line of it may be dirty, or its write-back
        // would land over a chain later.
        u8* const begin = static_cast<u8*>(static_cast<void*>(m_rings[i].get()));
        SyncDCache(begin, begin + ring_bytes);

        m_chain_rings[i].qwords = { m_rings[i].get(), qwords };
    }

    m_list.init(scratchpad(), scratchpad_drain(), RestartHook{ &Frames::restart_ring, this });
    m_ring = 0;
    m_fences = FenceCounter{};
    m_stats = {};
    m_total_restarts = 0;
    m_restart_logged = false;
    m_before_send = nullptr;
    return true;
}

void Frames::shutdown()
{
    if (!initialized())
    {
        return;
    }

    wait_idle();
    debug::gpu::set_chain({});

    for (mem::UniquePtr<Qword[]>& ring : m_rings)
    {
        ring.reset();
    }
    m_before_send = nullptr;
}

void Frames::begin_frame()
{
    EMBER_ASSERT(initialized() && !m_list.has_chain());

    m_ring ^= 1;
    m_list.begin(m_chain_rings[m_ring]);

    const u32 peak = m_list.counters().peak_ring_bytes;
    m_list.reset_counters();
    m_list.note_peak(peak);
    m_stats = {};
}

void Frames::kick()
{
    EMBER_ASSERT(initialized() && !m_list.in_direct());

    if (!m_list.has_chain())
    {
        return;
    }

    wait_idle();
    run_before_send();

    const Qword* const chain = m_list.close();
    const Qword* const end = m_chain_rings[m_ring].qwords.data() + m_list.ring_used_qwords();
    debug::gpu::set_chain(uncached(chain, end));

    send_chain_from_ring(Channel::Vif1, chain);
    m_fences.kicked();

    ++m_stats.kicks;
    m_stats.spr_drains = m_list.counters().spr_drains;
    m_stats.ring_restarts = m_list.counters().ring_restarts;
    m_stats.ring_bytes = m_list.ring_used_qwords() * 16;
}

void Frames::wait_idle()
{
    if (!m_fences.in_flight())
    {
        return;
    }

    const u32 start = time::cycles();
    wait(Channel::Vif1, "VIF1 DMA (a display-list chain)");
    gs::wait_finish("GS FINISH (a display-list chain)");
    m_fences.idle();
    m_stats.gpu_wait_cycles += time::cycles() - start;
}

void Frames::set_before_send(void (*action)(void*), void* user)
{
    m_before_send = action;
    m_before_send_user = user;
}

void Frames::run_before_send()
{
    if (m_before_send != nullptr)
    {
        void (*const action)(void*) = m_before_send;
        m_before_send = nullptr;
        action(m_before_send_user);
    }
}

void Frames::restart_ring(void* user)
{
    Frames& frames = *static_cast<Frames*>(user);

    // Costly on a console (the EE stops for the whole chain): the rings are sized from measured
    // peaks, so a restart means the frame outgrew them.
    if (!frames.m_restart_logged)
    {
        log::warning(log::Channel::Renderer, "Display list: a frame outgrew its %u KiB chain ring (restarted)",
                     static_cast<u32>(frames.m_chain_rings[0].qwords.size() * 16 / 1024));
        frames.m_restart_logged = true;
    }

    frames.kick();
    frames.wait_idle();
    frames.m_list.restart_ring();
    ++frames.m_total_restarts;
}

} // namespace ember::gfx::dma
