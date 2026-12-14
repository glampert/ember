// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: channel.cpp
// Brief: DMA kicks and waits on VIF1 and the GIF. See channel.hpp.
// ================================================================================================

#include "ember/engine/ps2/gfx/dma/channel.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/ps2/gfx/dma/tag.hpp"
#include "ember/engine/ps2/gfx/wait.hpp"

#include <ee_regs.h> // R_EE_*: register addresses
#include <kernel.h>  // SyncDCache

namespace ember::gfx::dma
{
namespace
{

// Dn_CHCR (the DMAC chapter of the EE User's Manual).
constexpr u32 kChcrFromMemory = 1u << 0;  // DIR
constexpr u32 kChcrChain = 1u << 2;       // MOD 1: source chain
constexpr u32 kChcrTransferTag = 1u << 6; // TTE: a tag's upper 64 bits go to the peripheral
constexpr u32 kChcrTagIrq = 1u << 7;      // TIE: a tag's IRQ bit ends the transfer
constexpr u32 kChcrStart = 1u << 8;       // STR

struct Registers
{
    volatile u32* chcr;
    volatile u32* madr;
    volatile u32* qwc;
    volatile u32* tadr;
};

Registers registers(Channel channel)
{
    if (channel == Channel::Vif1)
    {
        return { R_EE_D1_CHCR, R_EE_D1_MADR, R_EE_D1_QWC, R_EE_D1_TADR };
    }
    return { R_EE_D2_CHCR, R_EE_D2_MADR, R_EE_D2_QWC, R_EE_D2_TADR };
}

void clear_status(Channel channel)
{
    // A 1 clears a D_STAT status bit (0-9) and toggles a mask bit (16-25): only the channel's own.
    *R_EE_D_STAT = 1u << static_cast<u32>(channel);
}

void write_back(const void* begin, usize bytes)
{
    const u8* const start = static_cast<const u8*>(begin);
    SyncDCache(const_cast<u8*>(start), const_cast<u8*>(start + bytes));
}

} // namespace

void send_normal(Channel channel, std::span<const Qword> data)
{
    EMBER_ASSERT(!busy(channel));
    EMBER_ASSERT(!data.empty() && data.size() <= kMaxTagQwords);

    write_back(data.data(), data.size_bytes());
    clear_status(channel);

    const Registers reg = registers(channel);
    *reg.qwc = static_cast<u32>(data.size());
    *reg.madr = dma_address(data.data());
    *reg.chcr = kChcrFromMemory | kChcrTagIrq | kChcrStart;
}

void send_chain(Channel channel, std::span<const Qword> chain)
{
    EMBER_ASSERT(!busy(channel));
    EMBER_ASSERT(!chain.empty());

    write_back(chain.data(), chain.size_bytes());
    clear_status(channel);

    const Registers reg = registers(channel);
    *reg.qwc = 0;
    *reg.madr = 0;
    *reg.tadr = dma_address(chain.data());

    // VIF1 takes each tag's VIFcodes; the GIF would read them as a GIF tag.
    const u32 tte = channel == Channel::Vif1 ? kChcrTransferTag : 0u;
    *reg.chcr = kChcrFromMemory | kChcrChain | tte | kChcrTagIrq | kChcrStart;
}

void send_chain_from_ring(Channel channel, const Qword* first_tag)
{
    EMBER_ASSERT(!busy(channel));
    EMBER_ASSERT((dma_address(first_tag) & 15u) == 0);

    clear_status(channel);

    const Registers reg = registers(channel);
    *reg.qwc = 0;
    *reg.madr = 0;
    *reg.tadr = dma_address(first_tag);

    const u32 tte = channel == Channel::Vif1 ? kChcrTransferTag : 0u;
    *reg.chcr = kChcrFromMemory | kChcrChain | tte | kChcrTagIrq | kChcrStart;
}

void receive_vif1(std::span<Qword> data)
{
    EMBER_ASSERT(!busy(Channel::Vif1));
    EMBER_ASSERT((dma_address(data.data()) & 63u) == 0 && (data.size_bytes() & 63u) == 0);
    EMBER_ASSERT(!data.empty() && data.size() <= kMaxTagQwords);

    // Dirty lines of the target written back now cannot land over the DMA'd bytes later.
    write_back(data.data(), data.size_bytes());
    clear_status(Channel::Vif1);

    const Registers reg = registers(Channel::Vif1);
    *reg.qwc = static_cast<u32>(data.size());
    *reg.madr = dma_address(data.data());
    *reg.chcr = kChcrStart; // DIR 0: from the peripheral
}

bool busy(Channel channel)
{
    return (*registers(channel).chcr & kChcrStart) != 0;
}

void wait(Channel channel, const char* what)
{
    volatile u32* const chcr = registers(channel).chcr;
    wait_until([chcr] { return (*chcr & kChcrStart) == 0; }, what);
}

} // namespace ember::gfx::dma
