// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: gpu_decode.cpp
// Brief: Decoders for the graphics path dumps (gpu_decode.hpp).
//
// Derived from quake2-ps2: src/ps2/debug/pipeline_dump.cpp (the register decodes and what each
// field means for a stall, DescribeGifPacket, DecodeVifCode, DmaTagName, the chain trail and its
// last MSCAL). What changed: the decoders read words they are given and return facts as well as
// text, so they are tested on both platforms; the hardware reads are in engine/ps2/debug/gpu.cpp.
// ================================================================================================

#include "ember/engine/debug/gpu_decode.hpp"

#include <cstdarg>
#include <cstdio>

namespace ember::debug::gpu
{
namespace
{

constexpr u32 bits(u32 value, u32 first, u32 count)
{
    return (value >> first) & ((1u << count) - 1u);
}

// Appends to a NUL-terminated buffer, truncating.
class Writer final
{
public:
    explicit Writer(std::span<char> out)
        : m_out{ out }
    {
        if (!m_out.empty())
        {
            m_out[0] = '\0';
        }
    }

    EMBER_PRINTF_FMT(2, 3) void append(const char* fmt, ...)
    {
        if (m_out.size() <= m_length + 1)
        {
            return;
        }

        va_list args;
        va_start(args, fmt);
        const int written = std::vsnprintf(m_out.data() + m_length, m_out.size() - m_length, fmt, args);
        va_end(args);

        if (written > 0)
        {
            const usize room = m_out.size() - m_length - 1;
            m_length += static_cast<usize>(written) < room ? static_cast<usize>(written) : room;
        }
    }

    usize length() const { return m_length; }

private:
    std::span<char> m_out;
    usize m_length = 0;
};

// VIFcode commands (bit 31, the interrupt request, masked off).
constexpr u32 kVifStmask = 0x20;
constexpr u32 kVifStrow = 0x30;
constexpr u32 kVifStcol = 0x31;
constexpr u32 kVifMscal = 0x14;
constexpr u32 kVifMscalf = 0x15;
constexpr u32 kVifDirect = 0x50;
constexpr u32 kVifDirectHl = 0x51;

// DMA tag ids.
constexpr u32 kTagCnt = 1;
constexpr u32 kTagNext = 2;
constexpr u32 kTagRef = 3;
constexpr u32 kTagRefs = 4;
constexpr u32 kTagEnd = 7;

u32 vif_cmd(u32 code)
{
    return bits(code, 24, 7);
}

// DIRECT's IMM is a qword count, 0 meaning 65536.
u32 direct_qwords(u32 code)
{
    const u32 imm = bits(code, 0, 16);
    return imm != 0 ? imm : 65536u;
}

bool is_mscal(u32 cmd)
{
    return cmd == kVifMscal || cmd == kVifMscalf;
}

// The words after STMASK, STROW and STCOL are their data, not VIFcodes.
bool takes_data(u32 cmd)
{
    return cmd == kVifStmask || cmd == kVifStrow || cmd == kVifStcol;
}

} // namespace

// ------------------------------------------------------------------------------------------------
// Registers

usize format_d1_chcr(u32 chcr, u32 madr, u32 qwc, u32 tadr, std::span<char> out)
{
    static const char* const kModes[] = { "normal", "chain", "interleave", "?" };

    Writer text{ out };
    text.append("D1_CHCR %08x STR=%u (%s) MOD=%u (%s) TTE=%u TIE=%u ASP=%u | D1_MADR %08x D1_QWC %u D1_TADR %08x", chcr,
                bits(chcr, 8, 1), bits(chcr, 8, 1) != 0 ? "still running" : "finished", bits(chcr, 2, 2),
                kModes[bits(chcr, 2, 2)], bits(chcr, 6, 1), bits(chcr, 7, 1), bits(chcr, 4, 2), madr, qwc, tadr);
    return text.length();
}

usize format_d2_chcr(u32 chcr, u32 madr, u32 qwc, u32 tadr, std::span<char> out)
{
    // The GIF's own channel feeds PATH3 (uploads). VIF1's FLUSHA waits on PATH3 too, so a stalled
    // channel 2 deadlocks channel 1 without either looking wrong alone.
    Writer text{ out };
    text.append("D2_CHCR %08x STR=%u (%s) MOD=%u TTE=%u | D2_MADR %08x D2_QWC %u D2_TADR %08x", chcr, bits(chcr, 8, 1),
                bits(chcr, 8, 1) != 0 ? "still running" : "finished", bits(chcr, 2, 2), bits(chcr, 6, 1), madr, qwc,
                tadr);
    return text.length();
}

usize format_vif1_stat(u32 stat, std::span<char> out)
{
    static const char* const kVps[] = { "idle", "waiting for data", "decoding a VIFcode", "transferring" };

    Writer text{ out };
    text.append("VIF1_STAT %08x VPS=%s FQC=%u VEW=%u%s VGW=%u%s ER0=%u ER1=%u VSS=%u VFS=%u VIS=%u DBF=%u", stat,
                kVps[bits(stat, 0, 2)], bits(stat, 24, 5), bits(stat, 2, 1),
                bits(stat, 2, 1) != 0 ? " <- WAITING ON A VU1 MICROPROGRAM" : "", bits(stat, 3, 1),
                bits(stat, 3, 1) != 0 ? " <- WAITING ON THE GIF" : "", bits(stat, 12, 1), bits(stat, 13, 1),
                bits(stat, 8, 1), bits(stat, 9, 1), bits(stat, 10, 1), bits(stat, 7, 1));
    return text.length();
}

usize format_vif1_code(u32 code, u32 num, std::span<char> out)
{
    char decoded[64];
    decode_vif_code(code, decoded);

    Writer text{ out };
    text.append("VIF1_CODE %08x (%s) VIF1_NUM %u", code, decoded, num);
    return text.length();
}

usize format_gif_stat(u32 stat, std::span<char> out)
{
    static const char* const kPaths[] = { "idle", "PATH1 (VU1 XGKICK)", "PATH2 (VIF1 DIRECT)", "PATH3 (GIF DMA)" };

    Writer text{ out };
    text.append("GIF_STAT %08x APATH=%s OPH=%u%s FQC=%u P1Q=%u P2Q=%u P3Q=%u IP3=%u PSE=%u", stat,
                kPaths[bits(stat, 10, 2)], bits(stat, 9, 1),
                bits(stat, 9, 1) != 0 ? " <- A PATH IS OPEN: a packet has not reached EOP" : "", bits(stat, 24, 5),
                bits(stat, 8, 1), bits(stat, 7, 1), bits(stat, 6, 1), bits(stat, 5, 1), bits(stat, 3, 1));
    return text.length();
}

usize format_gif_tag(const u32 (&tag)[4], u32 count, std::span<char> out)
{
    // The tag the GIF is working through: a wrong NLOOP shows here as a count that never runs out.
    Writer text{ out };
    text.append("GIF_TAG %08x %08x %08x %08x NLOOP=%u EOP=%u FLG=%u NREG=%u GIF_CNT %08x", tag[0], tag[1], tag[2],
                tag[3], bits(tag[0], 0, 15), bits(tag[0], 15, 1), bits(tag[1], 26, 2), bits(tag[1], 28, 4), count);
    return text.length();
}

usize format_vpu_stat(u32 vpu_stat, std::span<char> out)
{
    // VU0 control register 29. VBS1 is the bit to trust; VGW1 (VU1 stalled in an XGKICK) is the VU
    // User's Manual's bit 12, unverified on a console (quake2-ps2).
    Writer text{ out };
    text.append("VPU_STAT %08x VBS1=%u%s VDS1=%u VTS1=%u VFS1=%u VGW1=%u%s", vpu_stat, bits(vpu_stat, 8, 1),
                bits(vpu_stat, 8, 1) != 0 ? " <- A VU1 MICROPROGRAM IS RUNNING" : " (idle)", bits(vpu_stat, 9, 1),
                bits(vpu_stat, 10, 1), bits(vpu_stat, 11, 1), bits(vpu_stat, 12, 1),
                bits(vpu_stat, 12, 1) != 0 ? " <- STALLED IN AN XGKICK" : "");
    return text.length();
}

usize format_gs_csr(u32 csr, std::span<char> out)
{
    Writer text{ out };
    text.append("GS_CSR %08x SIGNAL=%u FINISH=%u HSINT=%u VSINT=%u FIELD=%u", csr, bits(csr, 0, 1), bits(csr, 1, 1),
                bits(csr, 2, 1), bits(csr, 3, 1), bits(csr, 13, 1));
    return text.length();
}

bool path_busy(u32 d1_chcr, u32 vpu_stat, u32 gif_stat)
{
    return bits(d1_chcr, 8, 1) != 0 || bits(vpu_stat, 8, 1) != 0 || bits(gif_stat, 9, 1) != 0 ||
           bits(gif_stat, 10, 2) != 0;
}

// ------------------------------------------------------------------------------------------------
// VIFcodes and DMA tags

EMBER_COLD_FN u32 decode_vif_code(u32 code, std::span<char> out)
{
    const u32 cmd = vif_cmd(code);
    const u32 num = bits(code, 16, 8);
    const u32 imm = bits(code, 0, 16);

    Writer text{ out };
    if ((cmd & 0x60u) == 0x60u)
    {
        static const u32 kBits[] = { 32, 16, 8, 5 };
        text.append("UNPACK V%u-%u num %u addr %u%s%s%s", bits(cmd, 2, 2) + 1, kBits[bits(cmd, 0, 2)], num,
                    bits(imm, 0, 10), bits(imm, 15, 1) != 0 ? " +TOPS" : "", bits(imm, 14, 1) != 0 ? " unsigned" : "",
                    bits(cmd, 4, 1) != 0 ? " masked" : "");
        return 0;
    }

    switch (cmd)
    {
    case 0x00: text.append("NOP"); return 0;
    case 0x01: text.append("STCYCL cl %u wl %u", bits(imm, 0, 8), bits(imm, 8, 8)); return 0;
    case 0x02: text.append("OFFSET %u", bits(imm, 0, 10)); return 0;
    case 0x03: text.append("BASE %u", bits(imm, 0, 10)); return 0;
    case 0x04: text.append("ITOP %u", bits(imm, 0, 10)); return 0;
    case 0x05: text.append("STMOD %u", bits(imm, 0, 2)); return 0;
    case 0x06: text.append("MSKPATH3 %u", bits(imm, 15, 1)); return 0;
    case 0x07: text.append("MARK %04x", imm); return 0;
    case 0x10: text.append("FLUSHE"); return 0;
    case 0x11: text.append("FLUSH"); return 0;
    case 0x13: text.append("FLUSHA"); return 0;
    case kVifMscal: text.append("MSCAL %u", imm); return 0;
    case kVifMscalf: text.append("MSCALF %u", imm); return 0;
    case 0x17: text.append("MSCNT"); return 0;
    case kVifStmask: text.append("STMASK"); return 1;
    case kVifStrow: text.append("STROW"); return 4;
    case kVifStcol: text.append("STCOL"); return 4;
    case 0x4A: text.append("MPG num %u addr %u", num != 0 ? num : 256u, imm); return 0;
    case kVifDirect: text.append("DIRECT %u", direct_qwords(code)); return 0;
    case kVifDirectHl: text.append("DIRECTHL %u", direct_qwords(code)); return 0;
    default: text.append("?? %08x", code); return 0;
    }
}

const char* dma_tag_name(u32 id)
{
    static const char* const kNames[] = { "REFE", "CNT", "NEXT", "REF", "REFS", "CALL", "RET", "END" };
    return kNames[id & 7u];
}

// ------------------------------------------------------------------------------------------------
// GIF packets

EMBER_COLD_FN GifPacketInfo walk_gif_packet(std::span<const u32> words, bool first_packet_only)
{
    GifPacketInfo info;
    const u32 qwords = static_cast<u32>(words.size() / 4);
    bool open = false;

    u32 at = 0;
    while (at < qwords)
    {
        const u32 tag0 = words[at * 4];
        const u32 tag1 = words[at * 4 + 1];
        const u32 nloop = bits(tag0, 0, 15);
        const u32 eop = bits(tag0, 15, 1);
        const u32 flg = bits(tag1, 26, 2);
        const u32 nreg = bits(tag1, 28, 4) != 0 ? bits(tag1, 28, 4) : 16u;

        // PACKED: a qword per register; REGLIST: two registers to a qword; IMAGE: NLOOP qwords.
        const u32 data = flg == 0 ? nloop * nreg : flg == 1 ? (nloop * nreg + 1) / 2 : nloop;
        ++info.tags;

        if (at + 1 + data > qwords)
        {
            info.end = GifEnd::ShortData;
            info.needed = data;
            info.available = qwords - at - 1;
            info.qwords = qwords;
            return info;
        }

        at += 1 + data;
        open = eop == 0;
        if (eop != 0)
        {
            ++info.packets;
            if (first_packet_only)
            {
                info.qwords = at;
                info.end = GifEnd::Complete;
                return info;
            }
        }
    }

    info.qwords = at;
    info.end = open ? GifEnd::NoEop : GifEnd::Complete;
    return info;
}

EMBER_COLD_FN usize format_gif_packet(const GifPacketInfo& info, std::span<char> out)
{
    Writer text{ out };
    switch (info.end)
    {
    case GifEnd::Complete:
        text.append("%u tags in %u packets, all ending with EOP (%u qwords)", info.tags, info.packets, info.qwords);
        break;
    case GifEnd::NoEop:
        text.append("%u tags, %u packets closed; THE LAST ONE HAS NO EOP, so its path stays open", info.tags,
                    info.packets);
        break;
    case GifEnd::ShortData:
        text.append("tag %u needs %u qwords, %u follow: THE GIF WAITS FOR THE REST, HOLDING ITS PATH", info.tags,
                    info.needed, info.available);
        break;
    }
    return text.length();
}

// ------------------------------------------------------------------------------------------------
// Chain trails

EMBER_COLD_FN void walk_chain_trail(std::span<const u32> chain, u32 chain_address, u32 stop_qword, u32 keep, ChainTrail& out)
{
    out = ChainTrail{};
    const u32 kept_max = keep > 0 && keep < kMaxTrailTags ? keep : kMaxTrailTags;
    const u32 chain_qwords = static_cast<u32>(chain.size() / 4);
    const u32 chain_physical = chain_address & 0x0FFFFFFFu;

    if (stop_qword >= chain_qwords)
    {
        out.stopped = "D1_TADR is outside the chain";
        return;
    }

    u32 qw = 0;
    for (;;)
    {
        out.tags[out.walked % kept_max] = qw;
        ++out.walked;

        // The last MSCAL anywhere on the way, not only in the tags kept: it names the program that
        // ran last. The word after STMASK, STROW or STCOL is data, not a VIFcode.
        const u32 code0 = chain[qw * 4 + 2];
        const u32 code1 = chain[qw * 4 + 3];
        if (is_mscal(vif_cmd(code0)))
        {
            out.last_mscal = static_cast<s32>(bits(code0, 0, 16));
            out.last_mscal_qword = static_cast<s32>(qw);
        }
        if (is_mscal(vif_cmd(code1)) && !takes_data(vif_cmd(code0)))
        {
            out.last_mscal = static_cast<s32>(bits(code1, 0, 16));
            out.last_mscal_qword = static_cast<s32>(qw);
        }

        if (qw == stop_qword)
        {
            break;
        }

        const u32 tag0 = chain[qw * 4];
        const u32 id = bits(tag0, 28, 3);
        s64 next = -1;
        switch (id)
        {
        case kTagCnt:
        case kTagEnd: // the next kick's tags, if any, start after its data
            next = static_cast<s64>(qw) + 1 + bits(tag0, 0, 16);
            break;
        case kTagNext:
            next = (static_cast<s64>(chain[qw * 4 + 1] & 0x0FFFFFFFu) - static_cast<s64>(chain_physical)) / 16;
            break;
        case kTagRef:
        case kTagRefs: next = static_cast<s64>(qw) + 1; break;
        default: out.stopped = "stopped at a tag the renderer never writes"; break;
        }

        if (out.stopped != nullptr)
        {
            break;
        }
        if (next <= static_cast<s64>(qw) || next >= static_cast<s64>(chain_qwords))
        {
            out.stopped = "stopped: the next tag would be outside the chain or behind this one";
            break;
        }
        if (next > static_cast<s64>(stop_qword))
        {
            out.stopped = "went past D1_TADR: it is not on a tag boundary of this walk";
            break;
        }

        qw = static_cast<u32>(next);
    }

    // Oldest first.
    out.kept = out.walked < kept_max ? out.walked : kept_max;
    if (out.walked > kept_max)
    {
        u32 ordered[kMaxTrailTags];
        for (u32 i = 0; i < out.kept; ++i)
        {
            ordered[i] = out.tags[(out.walked - out.kept + i) % kept_max];
        }
        for (u32 i = 0; i < out.kept; ++i)
        {
            out.tags[i] = ordered[i];
        }
    }
}

EMBER_COLD_FN usize format_chain_tag(std::span<const u32> chain, u32 qword, bool at_tadr, std::span<char> out)
{
    const u32 chain_qwords = static_cast<u32>(chain.size() / 4);
    Writer text{ out };
    if (qword >= chain_qwords)
    {
        text.append("%5u: outside the chain", qword);
        return text.length();
    }

    const u32* const tag = &chain[qword * 4];
    const u32 id = bits(tag[0], 28, 3);

    char address[24] = "";
    if (id == 0 || id == kTagNext || id == kTagRef || id == kTagRefs)
    {
        std::snprintf(address, sizeof(address), " addr %08x", tag[1] & 0x7FFFFFFFu);
    }

    char code0[64];
    char code1[64];
    const u32 data_words = decode_vif_code(tag[2], code0);
    if (data_words > 0)
    {
        std::snprintf(code1, sizeof(code1), "(data %08x)", tag[3]);
    }
    else
    {
        decode_vif_code(tag[3], code1);
    }

    text.append("%5u: %-4s qwc %5u%s | %s | %s%s", qword, dma_tag_name(id), bits(tag[0], 0, 16), address, code0, code1,
                at_tadr ? "   <- D1_TADR" : "");

    // Only the second VIFcode can open a DIRECT whose payload is what follows the tag.
    const u32 cmd1 = vif_cmd(tag[3]);
    const bool payload_follows = id == kTagCnt || id == kTagNext || id == kTagEnd;
    if (data_words == 0 && (cmd1 == kVifDirect || cmd1 == kVifDirectHl) && payload_follows && qword + 1 < chain_qwords)
    {
        const u32 room = chain_qwords - qword - 1;
        const u32 direct = direct_qwords(tag[3]) < room ? direct_qwords(tag[3]) : room;
        char packet[160];
        format_gif_packet(walk_gif_packet(chain.subspan((qword + 1) * 4, direct * 4), false), packet);
        text.append(" | GIF: %s", packet);
    }

    return text.length();
}

EMBER_COLD_FN u32 format_qword_rows(std::span<const u32> words, u32 first_qword, std::span<char> out)
{
    // "  1023: 00000000 00000000 00000000 00000000\n" is 45 characters.
    constexpr usize kRowChars = 45;

    Writer text{ out };
    const u32 qwords = static_cast<u32>(words.size() / 4);
    u32 row = 0;
    for (; row < qwords; ++row)
    {
        if (out.size() < text.length() + kRowChars + 1)
        {
            break;
        }

        const u32* const w = &words[row * 4];
        text.append("  %4u: %08x %08x %08x %08x\n", first_qword + row, w[0], w[1], w[2], w[3]);
    }
    return row;
}

} // namespace ember::debug::gpu
