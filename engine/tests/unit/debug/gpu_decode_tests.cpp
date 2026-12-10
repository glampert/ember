// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: gpu_decode_tests.cpp
// Brief: The graphics path dumps' decoders (engine/debug/gpu_decode.hpp) on both platforms:
//        VIFcodes, DMA tags, GIF packets, chain trails over synthetic chains, register fields and
//        the hex rows. The hardware reads run in samples/crash-test (PCSX2).
// ================================================================================================

#include "ember/engine/debug/gpu_decode.hpp"
#include "ember/engine/test/test.hpp"

#include <array>
#include <cstring>
#include <string_view>

using namespace ember;
using namespace ember::debug::gpu;

namespace
{

bool contains(const char* text, std::string_view part)
{
    return std::string_view{ text }.find(part) != std::string_view::npos;
}

// VIFcodes.
constexpr u32 vif(u32 cmd, u32 num, u32 imm)
{
    return (cmd << 24) | (num << 16) | imm;
}
constexpr u32 kNop = vif(0x00, 0, 0);
constexpr u32 kFlush = vif(0x11, 0, 0);
constexpr u32 mscal(u32 address)
{
    return vif(0x14, 0, address);
}
constexpr u32 direct(u32 qwords)
{
    return vif(0x50, 0, qwords);
}

// GIF tag words 0 and 1: NLOOP, EOP, FLG, NREG.
constexpr u32 gif_tag0(u32 nloop, bool eop)
{
    return nloop | (eop ? 1u << 15 : 0u);
}
constexpr u32 gif_tag1(u32 flg, u32 nreg)
{
    return (flg << 26) | (nreg << 28);
}

// A chain of qwords built one at a time, at a made-up EE address.
constexpr u32 kChainAddress = 0x00200000u;

struct Chain
{
    std::array<u32, 256> words{};
    u32 qwords = 0;

    u32 tag(u32 id, u32 qwc, u32 address, u32 code0, u32 code1)
    {
        const u32 at = qwords;
        words[at * 4] = qwc | (id << 28);
        words[at * 4 + 1] = address;
        words[at * 4 + 2] = code0;
        words[at * 4 + 3] = code1;
        ++qwords;
        return at;
    }

    void data(u32 w0, u32 w1 = 0, u32 w2 = 0, u32 w3 = 0)
    {
        words[qwords * 4] = w0;
        words[qwords * 4 + 1] = w1;
        words[qwords * 4 + 2] = w2;
        words[qwords * 4 + 3] = w3;
        ++qwords;
    }

    std::span<const u32> span() const { return { words.data(), qwords * 4 }; }
};

constexpr u32 kCnt = 1;
constexpr u32 kNext = 2;
constexpr u32 kRef = 3;
constexpr u32 kEnd = 7;

} // namespace

EMBER_TEST(GpuDecode, VifCodes)
{
    char text[96];

    EMBER_CHECK_EQ(decode_vif_code(vif(0x6C, 3, 2), text), 0u);
    EMBER_CHECK(contains(text, "UNPACK V4-32 num 3 addr 2"));
    decode_vif_code(vif(0x7D, 8, 0xC005), text); // V4-16, masked, unsigned, +TOPS
    EMBER_CHECK(contains(text, "UNPACK V4-16 num 8 addr 5 +TOPS unsigned masked"));
    decode_vif_code(vif(0x62, 1, 0), text);
    EMBER_CHECK(contains(text, "UNPACK V1-8"));

    decode_vif_code(mscal(12), text);
    EMBER_CHECK(contains(text, "MSCAL 12"));
    decode_vif_code(vif(0x15, 0, 7), text);
    EMBER_CHECK(contains(text, "MSCALF 7"));
    decode_vif_code(kFlush, text);
    EMBER_CHECK(contains(text, "FLUSH"));
    decode_vif_code(vif(0x13, 0, 0), text);
    EMBER_CHECK(contains(text, "FLUSHA"));
    decode_vif_code(direct(12), text);
    EMBER_CHECK(contains(text, "DIRECT 12"));
    decode_vif_code(direct(0), text); // 0 is 65536
    EMBER_CHECK(contains(text, "DIRECT 65536"));
    decode_vif_code(vif(0x4A, 0, 1000), text); // NUM 0 is 256
    EMBER_CHECK(contains(text, "MPG num 256 addr 1000"));
    decode_vif_code(vif(0x01, 0, 0x0104), text);
    EMBER_CHECK(contains(text, "STCYCL cl 4 wl 1"));
    decode_vif_code(vif(0x06, 0, 0x8000), text);
    EMBER_CHECK(contains(text, "MSKPATH3 1"));
    decode_vif_code(vif(0x80 | 0x11, 0, 0), text); // the interrupt bit
    EMBER_CHECK(contains(text, "FLUSH"));

    // The words after these are data.
    EMBER_CHECK_EQ(decode_vif_code(vif(0x20, 0, 0), text), 1u);
    EMBER_CHECK_EQ(decode_vif_code(vif(0x30, 0, 0), text), 4u);
    EMBER_CHECK_EQ(decode_vif_code(vif(0x31, 0, 0), text), 4u);

    decode_vif_code(vif(0x08, 0, 0), text);
    EMBER_CHECK(contains(text, "?? 08000000"));
}

EMBER_TEST(GpuDecode, DmaTagNames)
{
    EMBER_CHECK(std::strcmp(dma_tag_name(0), "REFE") == 0);
    EMBER_CHECK(std::strcmp(dma_tag_name(1), "CNT") == 0);
    EMBER_CHECK(std::strcmp(dma_tag_name(2), "NEXT") == 0);
    EMBER_CHECK(std::strcmp(dma_tag_name(3), "REF") == 0);
    EMBER_CHECK(std::strcmp(dma_tag_name(7), "END") == 0);
    EMBER_CHECK(std::strcmp(dma_tag_name(15), "END") == 0); // masked to 3 bits
}

EMBER_TEST(GpuDecode, GifPackets)
{
    char text[160];

    // PACKED, 2 registers, NLOOP 3: 6 data qwords, then a second packet (IMAGE, NLOOP 2).
    std::array<u32, 4 * 11> words{};
    words[0] = gif_tag0(3, false);
    words[1] = gif_tag1(0, 2);
    words[7 * 4] = gif_tag0(2, true);
    words[7 * 4 + 1] = gif_tag1(2, 0);

    GifPacketInfo info = walk_gif_packet({ words.data(), 10 * 4 }, false);
    EMBER_CHECK(info.end == GifEnd::Complete);
    EMBER_CHECK_EQ(info.tags, 2u);
    EMBER_CHECK_EQ(info.packets, 1u);
    EMBER_CHECK_EQ(info.qwords, 10u);

    // One qword short of the IMAGE data: the GIF waits, holding its path.
    info = walk_gif_packet({ words.data(), 9 * 4 }, false);
    EMBER_CHECK(info.end == GifEnd::ShortData);
    EMBER_CHECK_EQ(info.needed, 2u);
    EMBER_CHECK_EQ(info.available, 1u);
    format_gif_packet(info, text);
    EMBER_CHECK(contains(text, "THE GIF WAITS"));

    // Only the first packet, with no EOP: the path stays open.
    info = walk_gif_packet({ words.data(), 7 * 4 }, false);
    EMBER_CHECK(info.end == GifEnd::NoEop);
    format_gif_packet(info, text);
    EMBER_CHECK(contains(text, "NO EOP"));

    // An XGKICK stops at its first EOP, whatever follows.
    words[0] = gif_tag0(3, true);
    info = walk_gif_packet({ words.data(), 11 * 4 }, true);
    EMBER_CHECK(info.end == GifEnd::Complete);
    EMBER_CHECK_EQ(info.qwords, 7u);

    // REGLIST: two registers to a qword, rounded up. NLOOP 3 x NREG 3 = 9 registers = 5 qwords.
    std::array<u32, 4 * 6> reglist{};
    reglist[0] = gif_tag0(3, true);
    reglist[1] = gif_tag1(1, 3);
    EMBER_CHECK(walk_gif_packet(reglist, false).end == GifEnd::Complete);
    EMBER_CHECK(walk_gif_packet({ reglist.data(), 5 * 4 }, false).end == GifEnd::ShortData);

    // NREG 0 means 16.
    std::array<u32, 4 * 17> sixteen{};
    sixteen[0] = gif_tag0(1, true);
    sixteen[1] = gif_tag1(0, 0);
    EMBER_CHECK(walk_gif_packet(sixteen, false).end == GifEnd::Complete);
    EMBER_CHECK(walk_gif_packet({ sixteen.data(), 16 * 4 }, false).end == GifEnd::ShortData);
}

EMBER_TEST(GpuDecode, ChainTrail)
{
    // CNT (2 data) -> REF -> NEXT (skips 3 qwords) -> CNT with MSCAL -> END
    Chain chain;
    chain.tag(kCnt, 2, 0, kFlush, kNop);
    chain.data(1);
    chain.data(2);
    const u32 ref = chain.tag(kRef, 4, 0x00300000u, kNop, vif(0x6C, 4, 2));
    const u32 next = chain.tag(kNext, 0, 0, kNop, kNop);
    chain.data(0);
    chain.data(0);
    chain.data(0);
    const u32 call = chain.tag(kCnt, 0, 0, kNop, mscal(0));
    const u32 end = chain.tag(kEnd, 0, 0, kNop, kNop);
    chain.words[next * 4 + 1] = kChainAddress + call * 16u; // NEXT's ADDR: the tag after the gap

    ChainTrail trail;
    walk_chain_trail(chain.span(), kChainAddress, end, 0, trail);
    EMBER_CHECK(trail.stopped == nullptr);
    EMBER_CHECK_EQ(trail.walked, 5u);
    EMBER_REQUIRE(trail.kept == 5);
    EMBER_CHECK_EQ(trail.tags[0], 0u);
    EMBER_CHECK_EQ(trail.tags[1], ref);
    EMBER_CHECK_EQ(trail.tags[2], next);
    EMBER_CHECK_EQ(trail.tags[3], call);
    EMBER_CHECK_EQ(trail.tags[4], end);
    EMBER_CHECK_EQ(trail.last_mscal, 0);
    EMBER_CHECK_EQ(trail.last_mscal_qword, static_cast<s32>(call));

    // Keeping the last two, oldest first.
    walk_chain_trail(chain.span(), kChainAddress, end, 2, trail);
    EMBER_REQUIRE(trail.kept == 2);
    EMBER_CHECK_EQ(trail.tags[0], call);
    EMBER_CHECK_EQ(trail.tags[1], end);
    EMBER_CHECK_EQ(trail.last_mscal, 0); // found before the kept tags

    // A NEXT's ADDR is physical: a kseg1 chain address walks the same.
    walk_chain_trail(chain.span(), kChainAddress | 0x20000000u, end, 0, trail);
    EMBER_CHECK(trail.stopped == nullptr);

    // A stop between tags is passed.
    walk_chain_trail(chain.span(), kChainAddress, 1, 0, trail);
    EMBER_CHECK(trail.stopped != nullptr && contains(trail.stopped, "went past"));

    // A stop outside the chain.
    walk_chain_trail(chain.span(), kChainAddress, 200, 0, trail);
    EMBER_CHECK(trail.stopped != nullptr);
}

EMBER_TEST(GpuDecode, ChainTrailStops)
{
    // A NEXT aimed backwards.
    Chain back;
    back.tag(kCnt, 0, 0, kNop, kNop);
    back.tag(kNext, 0, kChainAddress, kNop, kNop);
    const u32 last = back.tag(kEnd, 0, 0, kNop, kNop);
    ChainTrail trail;
    walk_chain_trail(back.span(), kChainAddress, last, 0, trail);
    EMBER_CHECK(trail.stopped != nullptr && contains(trail.stopped, "behind"));

    // A tag the renderer never writes (CALL).
    Chain call;
    call.tag(5, 0, 0, kNop, kNop);
    const u32 after = call.tag(kEnd, 0, 0, kNop, kNop);
    walk_chain_trail(call.span(), kChainAddress, after, 0, trail);
    EMBER_CHECK(trail.stopped != nullptr && contains(trail.stopped, "never writes"));
    EMBER_CHECK_EQ(trail.walked, 1u);

    // An MSCAL-looking word after STROW is its data, not a VIFcode.
    Chain data;
    const u32 only = data.tag(kEnd, 0, 0, vif(0x30, 0, 0), mscal(9));
    walk_chain_trail(data.span(), kChainAddress, only, 0, trail);
    EMBER_CHECK_EQ(trail.last_mscal, -1);

    // An MSCAL in the first VIFcode counts.
    Chain first;
    const u32 tag = first.tag(kEnd, 0, 0, mscal(9), kNop);
    walk_chain_trail(first.span(), kChainAddress, tag, 0, trail);
    EMBER_CHECK_EQ(trail.last_mscal, 9);
}

EMBER_TEST(GpuDecode, ChainTagWithDirect)
{
    // A CNT carrying a DIRECT of 3 qwords whose GIF tag wants 4: the packet the GIF waits on.
    Chain chain;
    const u32 tag = chain.tag(kCnt, 3, 0, kNop, direct(3));
    chain.data(gif_tag0(4, true), gif_tag1(2, 0));
    chain.data(0);
    chain.data(0);

    char text[256];
    format_chain_tag(chain.span(), tag, true, text);
    EMBER_CHECK(contains(text, "CNT"));
    EMBER_CHECK(contains(text, "DIRECT 3"));
    EMBER_CHECK(contains(text, "<- D1_TADR"));
    EMBER_CHECK(contains(text, "THE GIF WAITS"));

    // A REF carries an address and no payload after it.
    Chain ref;
    const u32 at = ref.tag(kRef, 2, 0x00301230u, kNop, direct(2));
    ref.data(0);
    format_chain_tag(ref.span(), at, false, text);
    EMBER_CHECK(contains(text, "REF"));
    EMBER_CHECK(contains(text, "addr 00301230"));
    EMBER_CHECK(!contains(text, "GIF:"));

    // STROW's data word is printed as data.
    Chain row;
    const u32 strow = row.tag(kCnt, 0, 0, vif(0x30, 0, 0), mscal(1));
    format_chain_tag(row.span(), strow, false, text);
    EMBER_CHECK(contains(text, "(data 14000001)"));
}

EMBER_TEST(GpuDecode, Registers)
{
    char text[256];

    format_vif1_stat((1u << 2) | (3u << 24), text);
    EMBER_CHECK(contains(text, "VEW=1 <- WAITING ON A VU1 MICROPROGRAM"));
    EMBER_CHECK(contains(text, "FQC=3"));
    format_vif1_stat(1u << 3, text);
    EMBER_CHECK(contains(text, "VGW=1 <- WAITING ON THE GIF"));

    format_gif_stat((2u << 10) | (1u << 9), text);
    EMBER_CHECK(contains(text, "APATH=PATH2"));
    EMBER_CHECK(contains(text, "OPH=1 <- A PATH IS OPEN"));

    format_vpu_stat(1u << 8, text);
    EMBER_CHECK(contains(text, "VBS1=1 <- A VU1 MICROPROGRAM IS RUNNING"));
    format_vpu_stat(0, text);
    EMBER_CHECK(contains(text, "(idle)"));

    format_d1_chcr((1u << 8) | (1u << 2), 0x100, 3, 0x00200040u, text);
    EMBER_CHECK(contains(text, "STR=1 (still running) MOD=1 (chain)"));
    EMBER_CHECK(contains(text, "D1_TADR 00200040"));

    const u32 tag[4] = { gif_tag0(7, true), gif_tag1(0, 2), 0, 0 };
    format_gif_tag(tag, 5, text);
    EMBER_CHECK(contains(text, "NLOOP=7 EOP=1 FLG=0 NREG=2"));

    format_gs_csr(1u << 1, text);
    EMBER_CHECK(contains(text, "FINISH=1"));

    format_vif1_code(mscal(4), 0, text);
    EMBER_CHECK(contains(text, "(MSCAL 4)"));

    EMBER_CHECK(!path_busy(0, 0, 0));
    EMBER_CHECK(path_busy(1u << 8, 0, 0));        // VIF1 DMA running
    EMBER_CHECK(path_busy(0, 1u << 8, 0));        // VU1 running
    EMBER_CHECK(path_busy(0, 0, 1u << 9));        // a path held open
    EMBER_CHECK(path_busy(0, 0, 3u << 10));       // PATH3 sending
    EMBER_CHECK(!path_busy(1u << 2, 1u << 9, 0)); // other bits
}

EMBER_TEST(GpuDecode, QwordRows)
{
    std::array<u32, 8> words{ 1, 2, 3, 4, 0xDEADBEEFu, 6, 7, 8 };
    char text[128];
    EMBER_CHECK_EQ(format_qword_rows(words, 1022, text), 2u);
    EMBER_CHECK(contains(text, "  1022: 00000001 00000002 00000003 00000004\n"));
    EMBER_CHECK(contains(text, "  1023: deadbeef 00000006 00000007 00000008\n"));

    // Only whole rows: one fits in 60 characters.
    char small[60];
    EMBER_CHECK_EQ(format_qword_rows(words, 0, small), 1u);
    EMBER_CHECK(!contains(small, "deadbeef"));
}
