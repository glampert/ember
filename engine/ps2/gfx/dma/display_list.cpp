// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: display_list.cpp
// Brief: The scratchpad display list: reservations, halves, drains and ring restarts.
//
// Ported from doom3-bfg-ps2: src/ps2/renderer/dma_list.cpp (docs/reuse.md).
// ================================================================================================

#include "ember/engine/ps2/gfx/dma/display_list.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/ps2/gfx/dma/tag.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"

namespace ember::gfx::dma
{

void DisplayList::init(std::span<Qword> scratchpad, DrainHook drain, RestartHook restart)
{
    EMBER_VERIFY_MSG(scratchpad.size() >= 2 * (kTerminatorQwords + 2) && scratchpad.size() % 2 == 0,
                     "display list scratchpad of %zu qwords", scratchpad.size());
    EMBER_VERIFY(drain.start != nullptr && drain.wait != nullptr && restart.restart != nullptr);

    m_scratchpad = scratchpad;
    m_drain = drain;
    m_restart = restart;
    m_half_qwords = static_cast<u32>(scratchpad.size() / 2);
    m_ring = nullptr;
    m_half = 0;
    m_used = 0;
    m_direct_tag = nullptr;
}

void DisplayList::begin(ChainRing& ring)
{
    EMBER_ASSERT(m_half_qwords != 0);
    EMBER_ASSERT(ring.qwords.size() >= kTerminatorQwords + 1 && (dma_address(ring.qwords.data()) & 63u) == 0);
    EMBER_ASSERT_MSG(m_ring == nullptr || (!has_chain() && m_direct_tag == nullptr),
                     "display list begun with an open chain");

    m_ring = &ring;
    m_ring_offset = 0;
    m_chain_start = 0;
    m_used = 0;
}

// ---- Commands ---------------------------------------------------------------------------------

std::span<Qword> DisplayList::cnt(u32 qwords, u32 vif0, u32 vif1)
{
    EMBER_ASSERT_MSG(m_direct_tag == nullptr, "a command inside an open DIRECT block");
    EMBER_ASSERT_MSG(qwords < m_half_qwords, "a CNT of %u qwords is larger than a scratchpad half", qwords);

    ensure(qwords + 1);
    Qword* const tag = reserve(qwords + 1);
    store(tag, dma::cnt(qwords).lo, vif0, vif1);
    return { tag + 1, qwords };
}

gs::GifWriter DisplayList::begin_direct(u32 max_qwords)
{
    EMBER_ASSERT_MSG(m_direct_tag == nullptr, "DIRECT blocks do not nest");
    EMBER_ASSERT_MSG(max_qwords >= 1 && max_qwords < m_half_qwords, "a DIRECT of %u qwords", max_qwords);

    ensure(max_qwords + 1);
    m_direct_tag = reserve(max_qwords + 1);
    m_direct_capacity = max_qwords;
    return gs::GifWriter{ { m_direct_tag + 1, max_qwords } };
}

void DisplayList::end_direct(gs::GifWriter& writer)
{
    EMBER_ASSERT_MSG(m_direct_tag != nullptr, "end_direct without begin_direct");
    EMBER_ASSERT(writer.written().data() == m_direct_tag + 1 && writer.used() <= m_direct_capacity);

    // The unused tail goes back; an empty block goes entirely.
    const u32 qwords = writer.used();
    m_used -= m_direct_capacity - qwords;
    if (qwords == 0)
    {
        m_used -= 1;
    }
    else
    {
        writer.finish(); // EOP on the last GIF tag
        store(m_direct_tag, dma::cnt(qwords).lo, vif::kNop, vif::direct(qwords));
    }

    m_direct_tag = nullptr;
    m_direct_capacity = 0;
}

std::span<Qword> DisplayList::unpack(vif::UnpackFormat format, u32 vectors, u32 address, u32 vif0,
                                     vif::UnpackAddress mode)
{
    const u32 qwords = vif::unpack_qwords(format, vectors);
    return cnt(qwords, vif0, vif::unpack(format, vectors, address, mode));
}

void DisplayList::ref(const void* data, u32 qwords, u32 vif0, u32 vif1)
{
    EMBER_ASSERT_MSG(m_direct_tag == nullptr, "a command inside an open DIRECT block");
    EMBER_ASSERT((dma_address(data) & 15u) == 0 && qwords >= 1 && qwords <= kMaxTagQwords);

    ensure(1);
    store(reserve(1), dma::ref(dma_address(data), qwords).lo, vif0, vif1);
}

void DisplayList::mpg_upload(u32 address, std::span<const Qword> code)
{
    u32 done = 0;
    const u32 total = static_cast<u32>(code.size()) * 2;
    while (done < total)
    {
        const u32 count = total - done < vif::kMaxMpgInstructions ? total - done : vif::kMaxMpgInstructions;
        ref(&code[done / 2], count / 2, vif::kNop, vif::mpg(count, address + done));
        done += count;
    }
}

// ---- Chains -----------------------------------------------------------------------------------

const Qword* DisplayList::close()
{
    EMBER_ASSERT_MSG(m_ring != nullptr && m_direct_tag == nullptr, "closing a chain inside a DIRECT block");

    // ensure() always left this room: no restart can happen here.
    EMBER_ASSERT(ring_used_qwords() + kTerminatorQwords <= m_ring->qwords.size());

    Qword* const finish = reserve(3);
    store(finish, dma::cnt(2).lo, vif::kFlush, vif::direct(2));
    const gs::GifTag tag = gs::ad_tag(1, true);
    finish[1].dw[0] = tag.lo;
    finish[1].dw[1] = tag.hi;
    finish[2].dw[0] = gs::finish();
    finish[2].dw[1] = static_cast<u64>(gs::Reg::Finish);

    store(reserve(1), dma::end(0).lo, vif::kNop, vif::kNop);

    drain();
    m_drain.wait(m_drain.user);

    const u32 used = ring_used_qwords();
    m_counters.peak_ring_bytes = used * 16 > m_counters.peak_ring_bytes ? used * 16 : m_counters.peak_ring_bytes;

    const Qword* const chain = m_ring->qwords.data() + m_chain_start;
    m_chain_start = used;
    return chain;
}

void DisplayList::restart_ring()
{
    EMBER_ASSERT(!has_chain() && m_used == 0);

    m_ring_offset = 0;
    m_chain_start = 0;
    ++m_counters.ring_restarts;
}

// ---- Reservations -----------------------------------------------------------------------------

void DisplayList::ensure(u32 qwords)
{
    EMBER_ASSERT_MSG(m_ring != nullptr, "display list used outside begin()/close()");

    const u32 needed = qwords + kTerminatorQwords;
    EMBER_ASSERT_MSG(needed <= m_ring->qwords.size(), "a reservation of %u qwords is larger than the ring", needed);

    if (ring_used_qwords() + needed > m_ring->qwords.size())
    {
        m_restart.restart(m_restart.user);
    }
}

Qword* DisplayList::reserve(u32 qwords)
{
    EMBER_ASSERT(qwords >= 1 && qwords <= m_half_qwords);

    if (m_used + qwords > m_half_qwords)
    {
        drain();
    }

    Qword* const at = half_base() + m_used;
    m_used += qwords;
    return at;
}

void DisplayList::store(Qword* at, u64 tag_lo, u32 vif0, u32 vif1)
{
    at->dw[0] = tag_lo;
    at->sw[2] = vif0;
    at->sw[3] = vif1;
}

void DisplayList::drain()
{
    if (m_used == 0)
    {
        return;
    }

    // One drain at a time: the other half's must be done before this one starts (and before the
    // list writes into that half again).
    m_drain.wait(m_drain.user);
    m_drain.start(m_drain.user, half_base(), m_used, m_ring->qwords.data() + m_ring_offset);

    m_ring_offset += m_used;
    m_half ^= 1;
    m_used = 0;
    ++m_counters.spr_drains;
}

} // namespace ember::gfx::dma
