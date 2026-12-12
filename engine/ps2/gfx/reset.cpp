// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: reset.cpp
// Brief: Resets of the paths into the GS. See reset.hpp.
//
// Moved from engine/ps2/debug/screen.cpp (derived from quake2-ps2 and doom3-bfg-ps2's
// scr_print.cpp, docs/reuse.md) so gs::Device claims the paths the same way.
// ================================================================================================

#include "ember/engine/ps2/gfx/reset.hpp"

#include "ember/engine/types.hpp"

#include <ee_regs.h> // R_EE_*: register addresses

namespace ember::gfx
{
namespace
{

// D_CTRL.DMAE: the global enable. D_ENABLER/D_ENABLEW.CPND: suspend every channel.
constexpr u32 kDmaCtrlEnable = 1u << 0;
constexpr u32 kDmaEnableSuspend = 1u << 16;

// VIF1_FBRST.RST, GIF_CTRL.RST, and VU1's reset in VU0 control register 28 (FBRST).
constexpr u32 kVif1FbrstReset = 1u << 0;
constexpr u32 kGifCtrlReset = 1u << 0;
constexpr u32 kVuFbrstResetVu1 = 1u << 9;

// COP0 Status.CU2: COP2 (VU0 macro mode) instructions usable.
constexpr u32 kCop0StatusCu2 = 1u << 30;

// D_STAT status bits of every channel but SIF0/1/2 (bits 5-7), which the IOP RPC layer owns, plus
// the stall, MFIFO-empty and bus-error bits.
constexpr u32 kDmaStatNonSifBits = 0xFF1Fu;

// D2_SADR, which has no R_EE_ macro but which Sony's DMAC init and the SDK debug screen both write.
constexpr u32 kD2SadrAddress = 0x1000A080u;

} // namespace

void reset_paths()
{
    // Stop the VIF1 chain and any GIF transfer: the rest of an interrupted upload would reach the
    // reset GIF as tags. A running channel stops only with the DMAC suspended.
    const u32 dma_enable = *R_EE_D_ENABLER;
    *R_EE_D_ENABLEW = dma_enable | kDmaEnableSuspend;
    *R_EE_D1_CHCR = 0;
    *R_EE_D2_CHCR = 0;
    *R_EE_D_ENABLEW = dma_enable;

    // VIF1 first, so it starts no further microprogram or DIRECT transfer.
    *R_EE_VIF1_FBRST = kVif1FbrstReset;

    // VU1, or a running program would XGKICK again (and one stalled in an XGKICK resume with half
    // a packet). Its reset is in VU0's control register 28, which needs COP2: without it this
    // would fault. Read-modify-write, as libgs does.
    u32 cop0_status = 0;
    asm volatile("mfc0 %0, $12" : "=r"(cop0_status));
    if ((cop0_status & kCop0StatusCu2) != 0)
    {
        u32 vu_fbrst = 0;
        asm volatile("cfc2 %0, $28" : "=r"(vu_fbrst));
        vu_fbrst |= kVuFbrstResetVu1;
        asm volatile("ctc2 %0, $28 \n\t"
                     "sync.p       \n\t"
                     :
                     : "r"(vu_fbrst)
                     : "memory");
    }

    // The GIF last: it drops the open path and anything queued.
    *R_EE_GIF_CTRL = kGifCtrlReset;
}

void reset_gif_channel()
{
    *reinterpret_cast<volatile u32*>(kD2SadrAddress) = 0;

    // The SDK routine this follows clears channel 3's CHCR here and never D2_CHCR, which current
    // ps2sdk reads as a typo. Kept: reset_paths stopped channel 2 already.
    *R_EE_D3_CHCR = 0;

    *R_EE_D2_TADR = 0;
    *R_EE_D2_MADR = 0;
    *R_EE_D2_ASR1 = 0;
    *R_EE_D2_ASR0 = 0;

    // A 1 clears a D_STAT status bit but toggles a mask bit (16-31): both writes stay in the low
    // half, so the masks, and the SIF channels, come out as they were.
    *R_EE_D_STAT = kDmaStatNonSifBits;
    *R_EE_D_STAT &= kDmaStatNonSifBits;

    *R_EE_D_CTRL = 0;
    *R_EE_D_PCR = 0;
    *R_EE_D_SQWC = 0;
    *R_EE_D_RBOR = 0;
    *R_EE_D_RBSR = 0;

    *R_EE_D_CTRL |= kDmaCtrlEnable;
}

} // namespace ember::gfx
