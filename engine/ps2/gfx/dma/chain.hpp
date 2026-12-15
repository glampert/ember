// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: chain.hpp
// Brief: ChainBuilder: a VIF1/GIF DMA source chain written into a caller's buffer, for one-shot
//        chains outside frames (gs::Device's uploads, capture, the 32/16 copy). Host-safe: no SDK
//        header. Frames go through dma::DisplayList (rendering.md §1.2) instead.
//
//   dma::ChainBuilder chain{ buffer };          // buffer: Align64 qwords the caller owns
//   chain.open_cnt(vif::kFlush, vif::kNop);     // a CNT whose data follows
//   ... chain.append(n) ...
//   chain.close_cnt();                          // patches QWC (and a DIRECT's count)
//   chain.ref(batch, qwords, vif::kNop, vif::unpack(...));
//   chain.end(vif::kNop, vif::kNop);
//
// The chain uses tags with VIFcodes in their upper half: VIF1's channel runs with TTE set. Data a
// REF points at is the caller's to write back from the D-cache before the kick (sys::write_back); the
// chain buffer itself is written back by dma::send_chain.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/ps2/gfx/dma/tag.hpp"
#include "ember/engine/ps2/gfx/vif/vif.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::gfx::dma
{

class ChainBuilder final
{
public:
    explicit ChainBuilder(std::span<Qword> buffer)
        : m_buffer{ buffer }
    {
    }

    ChainBuilder(const ChainBuilder&) = delete;
    ChainBuilder& operator=(const ChainBuilder&) = delete;

    void reset()
    {
        m_used = 0;
        m_open = -1;
        m_open_direct = false;
    }

    // A CNT whose data follows; close_cnt() sets its QWC. With vif1 a DIRECT (open_direct), the
    // DIRECT's count is patched too.
    void open_cnt(u32 vif0 = vif::kNop, u32 vif1 = vif::kNop)
    {
        EMBER_ASSERT(m_open < 0);
        m_open = static_cast<s32>(m_used);
        m_open_direct = false;
        store_tag(next(), cnt(0, vif0, vif1));
    }

    // A CNT carrying a GIF packet over PATH2: the DIRECT's count is the data appended.
    void open_direct(u32 vif0 = vif::kNop)
    {
        open_cnt(vif0, vif::direct(1));
        m_open_direct = true;
    }

    // Room for qwords inside the open CNT.
    std::span<Qword> append(u32 qwords)
    {
        EMBER_ASSERT(m_open >= 0 && qwords <= remaining());
        const std::span<Qword> data = m_buffer.subspan(m_used, qwords);
        m_used += qwords;
        return data;
    }

    void close_cnt()
    {
        EMBER_ASSERT(m_open >= 0);
        const u32 tag_index = static_cast<u32>(m_open);
        const u32 qwords = m_used - tag_index - 1;
        EMBER_ASSERT(qwords <= kMaxTagQwords);

        Qword& tag = m_buffer[tag_index];
        tag.dw[0] |= qwords & 0xFFFFu;
        if (m_open_direct)
        {
            EMBER_ASSERT(qwords >= 1);
            tag.sw[3] = vif::direct(qwords);
        }

        m_open = -1;
        m_open_direct = false;
    }

    // Data elsewhere in EE memory, qword aligned.
    void ref(const void* data, u32 qwords, u32 vif0 = vif::kNop, u32 vif1 = vif::kNop)
    {
        EMBER_ASSERT(m_open < 0 && qwords >= 1);
        store_tag(next(), dma::ref(dma_address(data), qwords, vif0, vif1));
    }

    // Loads a microprogram at `address` (in instructions): REFs of at most 256 instructions, each
    // behind its MPG. `code` is whole qwords (two instructions each).
    void mpg_upload(u32 address, std::span<const Qword> code)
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

    // Ends the chain: an END tag with no data.
    void end(u32 vif0 = vif::kNop, u32 vif1 = vif::kNop)
    {
        EMBER_ASSERT(m_open < 0);
        store_tag(next(), dma::end(0, vif0, vif1));
    }

    const Qword* data() const { return m_buffer.data(); }
    u32 used() const { return m_used; }
    u32 remaining() const { return static_cast<u32>(m_buffer.size()) - m_used; }
    std::span<const Qword> written() const { return m_buffer.first(m_used); }

private:
    Qword& next()
    {
        EMBER_ASSERT(m_used < m_buffer.size());
        return m_buffer[m_used++];
    }

    std::span<Qword> m_buffer;
    u32 m_used = 0;
    s32 m_open = -1;
    bool m_open_direct = false;
};

} // namespace ember::gfx::dma
