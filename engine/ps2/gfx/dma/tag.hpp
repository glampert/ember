// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: tag.hpp
// Brief: DMA source-chain tags (EE User's Manual, DMAC chapter), in place of ps2sdk's
//        DMA_SET_TAG and packet2's chain helpers. Host-safe: no SDK header.
//
// A tag is one qword: QWC (0-15), PCE (26-27), ID (28-30), IRQ (31), ADDR (32-62) and SPR (63) in
// the low 64 bits; with VIF1's TTE set, the high 64 bits go to the VIF as two VIFcodes (a NOP pair
// when there is nothing to say). CNT and END carry their data right behind the tag; REF and REFS
// point at it elsewhere; NEXT, CALL and RET move the chain.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/types.hpp"

namespace ember::gfx::dma
{

enum class TagId : u8
{
    Refe = 0, // REF, then the chain ends
    Cnt = 1,  // data follows the tag; the next tag follows the data
    Next = 2, // data follows the tag; the next tag is at ADDR
    Ref = 3,  // data at ADDR; the next tag follows this one
    Refs = 4, // REF with stall control
    Call = 5, // data follows; the next tag is at ADDR, this one's end is pushed
    Ret = 6,  // data follows; the next tag is the one pushed
    End = 7,  // data follows, then the chain ends
};

// The largest QWC.
constexpr u32 kMaxTagQwords = 0xFFFF;

struct Tag
{
    u64 lo = 0;
    u32 vif0 = 0;
    u32 vif1 = 0;
};

constexpr Tag make_tag(TagId id, u32 qwords, u32 address, u32 vif0 = 0, u32 vif1 = 0, bool irq = false)
{
    EMBER_ASSERT(qwords <= kMaxTagQwords);
    EMBER_ASSERT((address & 0xFu) == 0); // qword aligned
    Tag tag;
    tag.lo = static_cast<u64>(qwords & 0xFFFFu) | (static_cast<u64>(static_cast<u8>(id) & 7u) << 28) |
             (irq ? u64{ 1 } << 31 : u64{ 0 }) | (static_cast<u64>(address & 0x7FFFFFFFu) << 32);
    tag.vif0 = vif0;
    tag.vif1 = vif1;
    return tag;
}

constexpr Tag cnt(u32 qwords, u32 vif0 = 0, u32 vif1 = 0)
{
    return make_tag(TagId::Cnt, qwords, 0, vif0, vif1);
}

constexpr Tag end(u32 qwords, u32 vif0 = 0, u32 vif1 = 0)
{
    return make_tag(TagId::End, qwords, 0, vif0, vif1);
}

constexpr Tag ref(u32 address, u32 qwords, u32 vif0 = 0, u32 vif1 = 0)
{
    return make_tag(TagId::Ref, qwords, address, vif0, vif1);
}

constexpr Tag refe(u32 address, u32 qwords, u32 vif0 = 0, u32 vif1 = 0)
{
    return make_tag(TagId::Refe, qwords, address, vif0, vif1);
}

constexpr Tag refs(u32 address, u32 qwords, u32 vif0 = 0, u32 vif1 = 0)
{
    return make_tag(TagId::Refs, qwords, address, vif0, vif1);
}

constexpr Tag next(u32 address, u32 qwords, u32 vif0 = 0, u32 vif1 = 0)
{
    return make_tag(TagId::Next, qwords, address, vif0, vif1);
}

constexpr Tag call(u32 address, u32 qwords, u32 vif0 = 0, u32 vif1 = 0)
{
    return make_tag(TagId::Call, qwords, address, vif0, vif1);
}

constexpr Tag ret(u32 qwords, u32 vif0 = 0, u32 vif1 = 0)
{
    return make_tag(TagId::Ret, qwords, 0, vif0, vif1);
}

inline void store_tag(Qword& out, const Tag& tag)
{
    out.dw[0] = tag.lo;
    out.sw[2] = tag.vif0;
    out.sw[3] = tag.vif1;
}

// The 32-bit address a tag or a channel register takes for EE memory. On the host the tests'
// pointers are 64-bit; only the low 31 bits survive (a tag's ADDR field is 31 bits wide), which
// the tests' decoders never follow. Without the mask, a host pointer whose bit 31 is set would
// not equal the address a tag encodes for it. EE pointers never have bit 31 set, and MADR's bit
// 31 is the SPR flag, so the PS2 passes the pointer through untouched.
inline u32 dma_address(const void* pointer)
{
#if EMBER_PLATFORM_PS2
    return static_cast<u32>(reinterpret_cast<usize>(pointer));
#else
    return static_cast<u32>(reinterpret_cast<usize>(pointer)) & 0x7FFFFFFFu;
#endif
}

} // namespace ember::gfx::dma
