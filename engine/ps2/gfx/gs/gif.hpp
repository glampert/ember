// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: gif.hpp
// Brief: GIF tags and the GifWriter, the PACKED A+D / IMAGE packet builder (rendering.md §1.1).
//        Host-safe: no SDK header.
//
// A GIF tag is one qword: NLOOP (0-14), EOP (15), PRE (46), PRIM (47-57), FLG (58-59) and NREG
// (60-63) in the low 64 bits, the register descriptors a nibble each in the high 64. gif_regs()
// packs the descriptors and counts them, so NREG cannot disagree with the list.
//
// The GifWriter writes tags without EOP and finish() sets EOP on the last one: one packet may
// hold several tags, and only its last may end it (the GIF stops at the first EOP, gs-renderer.md).
//
//   gs::GifWriter writer{ buffer };
//   writer.begin_ad();
//   writer.set(gs::Reg::Prmodecont, gs::prmodecont(true));
//   writer.set(gs::in_context(gs::Reg::Frame, gs::Context::First), gs::frame(0, 10, gs::Psm::Ct32, 0));
//   writer.end_ad();
//   const u32 qwords = writer.finish();
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::gfx::gs
{

enum class GifFlag : u8
{
    Packed = 0,
    Reglist = 1,
    Image = 2,
    Disable = 3,
};

// The register descriptors of PACKED and REGLIST tags.
enum class GifReg : u8
{
    Prim = 0x0,
    Rgbaq = 0x1,
    St = 0x2,
    Uv = 0x3,
    Xyzf2 = 0x4,
    Xyz2 = 0x5,
    Tex0Context1 = 0x6,
    Tex0Context2 = 0x7,
    ClampContext1 = 0x8,
    ClampContext2 = 0x9,
    Fog = 0xA,
    Xyzf3 = 0xC,
    Xyz3 = 0xD,
    Ad = 0xE,
    Nop = 0xF,
};

// A tag's descriptor nibbles and how many there are.
struct GifRegList
{
    u64 regs = 0;
    u32 count = 0;
};

template<typename... Regs>
constexpr GifRegList gif_regs(Regs... regs)
{
    static_assert(sizeof...(Regs) >= 1 && sizeof...(Regs) <= 16, "a GIF tag has 1 to 16 descriptors");

    GifRegList list;
    ((list.regs |= static_cast<u64>(static_cast<u8>(regs)) << (list.count++ * 4)), ...);
    return list;
}

struct GifTag
{
    u64 lo = 0;
    u64 hi = 0;
};

namespace detail
{

constexpr GifTag gif_tag(u32 nloop, bool eop, GifFlag flag, GifRegList regs, bool pre, u64 prim_value)
{
    EMBER_ASSERT(regs.count <= 16 && (regs.count >= 1 || flag == GifFlag::Image));
    GifTag tag;
    tag.lo = field(nloop, 15, 0) | bit(eop, 15) | bit(pre, 46) | field(prim_value, 11, 47) |
             field(static_cast<u64>(flag), 2, 58) | field(regs.count & 0xFu, 4, 60); // NREG 16 is 0
    tag.hi = regs.regs;
    return tag;
}

} // namespace detail

// A tag without PRE: PRIM is left as it is.
constexpr GifTag gif_tag(u32 nloop, bool eop, GifFlag flag, GifRegList regs)
{
    return detail::gif_tag(nloop, eop, flag, regs, false, 0);
}

// A tag that writes PRIM before its data (PRE 1).
constexpr GifTag gif_tag_with_prim(u32 nloop, bool eop, GifFlag flag, GifRegList regs, u64 prim_value)
{
    return detail::gif_tag(nloop, eop, flag, regs, true, prim_value);
}

// PACKED with one A+D descriptor: each of the NLOOP qwords writes one register.
constexpr GifTag ad_tag(u32 nloop, bool eop)
{
    return gif_tag(nloop, eop, GifFlag::Packed, gif_regs(GifReg::Ad));
}

// IMAGE: NLOOP qwords of HOST->LOCAL pixels follow.
constexpr GifTag image_tag(u32 qwords, bool eop)
{
    return detail::gif_tag(qwords, eop, GifFlag::Image, GifRegList{}, false, 0);
}

// The NLOOP field's largest value.
constexpr u32 kMaxGifLoops = 0x7FFF;

class GifWriter final
{
public:
    explicit GifWriter(std::span<Qword> out)
        : m_out{ out }
    {
    }

    GifWriter(const GifWriter&) = delete;
    GifWriter& operator=(const GifWriter&) = delete;

    // An A+D run: each set() writes one register. end_ad() patches the tag's NLOOP.
    void begin_ad()
    {
        EMBER_ASSERT(m_ad_tag < 0);
        m_ad_tag = static_cast<s32>(m_used);
        write_tag(ad_tag(0, false));
    }

    void set(Reg reg, u64 value)
    {
        EMBER_ASSERT(m_ad_tag >= 0);
        Qword& q = next();
        q.dw[0] = value;
        q.dw[1] = static_cast<u64>(reg);
    }

    void end_ad()
    {
        EMBER_ASSERT(m_ad_tag >= 0);
        const u32 loops = m_used - static_cast<u32>(m_ad_tag) - 1;
        EMBER_ASSERT(loops <= kMaxGifLoops);
        m_out[static_cast<u32>(m_ad_tag)].dw[0] |= detail::field(loops, 15, 0);
        m_ad_tag = -1;
    }

    // A tag written as is (without EOP: finish() sets it), and the qwords for its data.
    void tag(const GifTag& tag)
    {
        EMBER_ASSERT(m_ad_tag < 0);
        EMBER_ASSERT((tag.lo & (u64{ 1 } << 15)) == 0); // EOP is finish()'s
        write_tag(tag);
    }

    std::span<Qword> reserve(u32 qwords)
    {
        EMBER_ASSERT(qwords <= remaining());
        const std::span<Qword> data = m_out.subspan(m_used, qwords);
        m_used += qwords;
        return data;
    }

    // Sets EOP on the last tag and returns the qwords written.
    u32 finish()
    {
        EMBER_ASSERT(m_ad_tag < 0 && m_last_tag >= 0);
        m_out[static_cast<u32>(m_last_tag)].dw[0] |= u64{ 1 } << 15;
        return m_used;
    }

    u32 used() const { return m_used; }
    u32 remaining() const { return static_cast<u32>(m_out.size()) - m_used; }
    std::span<const Qword> written() const { return m_out.first(m_used); }

private:
    Qword& next()
    {
        EMBER_ASSERT(m_used < m_out.size());
        return m_out[m_used++];
    }

    void write_tag(const GifTag& tag)
    {
        m_last_tag = static_cast<s32>(m_used);
        Qword& q = next();
        q.dw[0] = tag.lo;
        q.dw[1] = tag.hi;
    }

    std::span<Qword> m_out;
    u32 m_used = 0;
    s32 m_ad_tag = -1;
    s32 m_last_tag = -1;
};

} // namespace ember::gfx::gs
