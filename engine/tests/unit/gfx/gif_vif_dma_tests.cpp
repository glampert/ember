// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: gif_vif_dma_tests.cpp
// Brief: GIF tags and the GifWriter (engine/ps2/gfx/gs/gif.hpp), VIFcodes (vif/vif.hpp), DMA tags
//        and the ChainBuilder (dma/tag.hpp, chain.hpp) on both platforms: hand-assembled values,
//        the counts the hardware encodes as 0, and round trips through the graphics path dumps'
//        decoders (engine/debug/gpu_decode.hpp).
// ================================================================================================

#include "ember/engine/debug/gpu_decode.hpp"
#include "ember/engine/ps2/gfx/dma/chain.hpp"
#include "ember/engine/ps2/gfx/dma/tag.hpp"
#include "ember/engine/ps2/gfx/gs/gif.hpp"
#include "ember/engine/ps2/gfx/vif/vif.hpp"
#include "ember/engine/test/test.hpp"

#include <span>
#include <string_view>

using namespace ember;
using namespace ember::gfx;

namespace
{

bool contains(const char* text, std::string_view part)
{
    return std::string_view{ text }.find(part) != std::string_view::npos;
}

std::span<const u32> words_of(std::span<const Qword> qwords)
{
    return { static_cast<const u32*>(static_cast<const void*>(qwords.data())), qwords.size() * 4 };
}

std::string_view decoded(u32 vif_code)
{
    static char s_text[96];
    debug::gpu::decode_vif_code(vif_code, s_text);
    return s_text;
}

} // namespace

EMBER_TEST(GifTags, Layout)
{
    // PACKED A+D, NLOOP 14, EOP: NREG 1 at bit 60, the A+D descriptor (0xE) in the high half.
    const gs::GifTag ad = gs::ad_tag(14, true);
    EMBER_CHECK_EQ(ad.lo, u64{ 14 | 0x8000 } | (u64{ 1 } << 60));
    EMBER_CHECK_EQ(ad.hi, u64{ 0xE });

    // RGBAQ then XYZ2, with PRE and a PRIM value: descriptors packed from the lowest nibble.
    const u64 prim_value = gs::prim({ .type = gs::PrimType::Triangle, .shading = gs::Shading::Gouraud });
    const gs::GifTag vertices = gs::gif_tag_with_prim(3, false, gs::GifFlag::Packed,
                                                      gs::gif_regs(gs::GifReg::Rgbaq, gs::GifReg::Xyz2), prim_value);
    EMBER_CHECK_EQ(vertices.lo, u64{ 3 } | (u64{ 1 } << 46) | (prim_value << 47) | (u64{ 2 } << 60));
    EMBER_CHECK_EQ(vertices.hi, u64{ 0x51 });

    // IMAGE: FLG 2, NREG 0.
    const gs::GifTag image = gs::image_tag(16, true);
    EMBER_CHECK_EQ(image.lo, u64{ 16 | 0x8000 } | (u64{ 2 } << 58));

    // Sixteen descriptors are NREG 0.
    using R = gs::GifReg;
    const gs::GifRegList sixteen =
        gs::gif_regs(R::Prim, R::Rgbaq, R::St, R::Uv, R::Xyzf2, R::Xyz2, R::Tex0Context1, R::Tex0Context2,
                     R::ClampContext1, R::ClampContext2, R::Fog, R::Xyzf3, R::Xyz3, R::Ad, R::Nop, R::Nop);
    EMBER_CHECK_EQ(sixteen.count, 16u);
    EMBER_CHECK_EQ(gs::gif_tag(1, false, gs::GifFlag::Reglist, sixteen).lo >> 60, u64{ 0 });
    EMBER_CHECK_EQ(sixteen.regs, u64{ 0xFFEDCA9876543210 });
}

EMBER_TEST(GifTags, WriterEndsOnlyTheLastTag)
{
    Qword buffer[16] = {};
    gs::GifWriter writer{ buffer };

    writer.begin_ad();
    writer.set(gs::Reg::PrModeCont, gs::prmodecont(true));
    writer.set(gs::Reg::ColClamp, gs::colclamp(true));
    writer.set(gs::Reg::Dthe, gs::dthe(false));
    writer.end_ad();

    writer.tag(gs::image_tag(4, false));
    writer.reserve(4);
    EMBER_CHECK_EQ(writer.finish(), 9u);

    // The A+D tag: NLOOP 3, no EOP; each data qword is the value, then the address.
    EMBER_CHECK_EQ(buffer[0].dw[0] & 0xFFFFu, u64{ 3 });
    EMBER_CHECK_EQ(buffer[2].dw[0], u64{ 1 });
    EMBER_CHECK_EQ(buffer[2].dw[1], u64{ 0x46 });
    EMBER_CHECK_EQ(buffer[4].dw[0] & 0xFFFFu, u64{ 4 | 0x8000 }); // the image tag ends the packet

    // One packet, two tags, ending inside the qwords (gpu_decode's walker).
    const debug::gpu::GifPacketInfo info =
        debug::gpu::walk_gif_packet(words_of(std::span<const Qword>{ buffer, writer.used() }), false);
    EMBER_CHECK(info.end == debug::gpu::GifEnd::Complete);
    EMBER_CHECK_EQ(info.tags, 2u);
    EMBER_CHECK_EQ(info.packets, 1u);
    EMBER_CHECK_EQ(writer.remaining(), 7u);
}

EMBER_TEST(VifCodes, Encoding)
{
    EMBER_CHECK_EQ(vif::kNop, 0u);
    EMBER_CHECK_EQ(vif::kFlush, 0x11000000u);
    EMBER_CHECK_EQ(vif::with_irq(vif::kNop), 0x80000000u);
    EMBER_CHECK_EQ(vif::stcycl(1, 1), 0x01000101u);
    EMBER_CHECK_EQ(vif::base(40), 0x03000028u);
    EMBER_CHECK_EQ(vif::offset(306), 0x02000132u);
    EMBER_CHECK_EQ(vif::itop(5), 0x04000005u);
    EMBER_CHECK_EQ(vif::mskpath3(true), 0x06008000u);
    EMBER_CHECK_EQ(vif::mskpath3(false), 0x06000000u);
    EMBER_CHECK_EQ(vif::mscal(1024), 0x14000400u);
    EMBER_CHECK_EQ(vif::mscnt(), 0x17000000u);

    // The counts encoded as 0: 256 instructions, 65536 qwords, 256 vectors.
    EMBER_CHECK_EQ(vif::mpg(32, 0), 0x4A200000u);
    EMBER_CHECK_EQ(vif::mpg(256, 512), 0x4A000200u);
    EMBER_CHECK_EQ(vif::direct(6), 0x50000006u);
    EMBER_CHECK_EQ(vif::direct(65536), 0x50000000u);
    EMBER_CHECK_EQ(vif::directhl(2), 0x51000002u);
    EMBER_CHECK_EQ(vif::unpack(vif::UnpackFormat::V4_32, 3, 2), 0x6C030002u);
    EMBER_CHECK_EQ(vif::unpack(vif::UnpackFormat::V4_32, 256, 0), 0x6C000000u);
    EMBER_CHECK_EQ(vif::unpack(vif::UnpackFormat::V3_16, 1, 5, vif::UnpackAddress::AddTops, vif::UnpackExtend::Zero),
                   0x6901C005u);

    // The data an UNPACK takes, in whole qwords.
    EMBER_CHECK_EQ(vif::unpack_qwords(vif::UnpackFormat::V4_32, 3), 3u);
    EMBER_CHECK_EQ(vif::unpack_qwords(vif::UnpackFormat::V3_32, 3), 3u);
    EMBER_CHECK_EQ(vif::unpack_qwords(vif::UnpackFormat::V2_16, 5), 2u);
    EMBER_CHECK_EQ(vif::unpack_qwords(vif::UnpackFormat::S8, 5), 1u);
    EMBER_CHECK_EQ(vif::unpack_qwords(vif::UnpackFormat::V4_5, 9), 2u);
}

EMBER_TEST(VifCodes, DecodeRoundTrip)
{
    EMBER_CHECK(contains(decoded(vif::direct(6)).data(), "DIRECT"));
    EMBER_CHECK(contains(decoded(vif::mscal(0)).data(), "MSCAL 0"));
    EMBER_CHECK(contains(decoded(vif::mpg(256, 0)).data(), "MPG"));
    EMBER_CHECK(contains(decoded(vif::unpack(vif::UnpackFormat::V4_32, 3, 2)).data(), "V4-32"));
    EMBER_CHECK(contains(decoded(vif::kFlushA).data(), "FLUSHA"));
}

EMBER_TEST(DmaTags, Encoding)
{
    const dma::Tag cnt = dma::cnt(3, vif::kFlush, vif::kNop);
    EMBER_CHECK_EQ(cnt.lo, u64{ 0x10000003 });
    EMBER_CHECK_EQ(cnt.vif0, vif::kFlush);

    EMBER_CHECK_EQ(dma::ref(0x1000, 5).lo, u64{ 5 | (3u << 28) } | (u64{ 0x1000 } << 32));
    EMBER_CHECK_EQ(dma::refs(0x2000, 1).lo, u64{ 1 | (4u << 28) } | (u64{ 0x2000 } << 32));
    EMBER_CHECK_EQ(dma::next(0x00100000, 2).lo, u64{ 2 | (2u << 28) } | (u64{ 0x00100000 } << 32));
    EMBER_CHECK_EQ(dma::end(0).lo, u64{ 0x70000000 });
    EMBER_CHECK_EQ(dma::refe(0x10, 0).lo, u64{ 0x10 } << 32);
    EMBER_CHECK_EQ(dma::call(0x20, 1).lo, u64{ 1 | (5u << 28) } | (u64{ 0x20 } << 32));
    EMBER_CHECK_EQ(dma::ret(0).lo, u64{ 6u << 28 });

    Qword q = {};
    dma::store_tag(q, dma::cnt(2, 0x11111111u, 0x22222222u));
    EMBER_CHECK(q.dw[0] == 0x10000002 && q.sw[2] == 0x11111111u && q.sw[3] == 0x22222222u);
}

EMBER_TEST(DmaChain, BuildsAWalkableChain)
{
    alignas(16) static Qword s_buffer[64];
    alignas(16) static Qword s_data[4];
    alignas(16) static Qword s_program[150]; // 300 instructions: an MPG of 256, then one of 44

    dma::ChainBuilder chain{ s_buffer };

    chain.open_cnt(vif::kFlush, vif::kNop);
    chain.close_cnt();

    chain.open_direct();
    gs::GifWriter writer{ chain.append(3) };
    writer.begin_ad();
    writer.set(gs::Reg::Finish, gs::finish());
    writer.end_ad();
    writer.tag(gs::image_tag(0, false));
    EMBER_CHECK_EQ(writer.finish(), 3u);
    chain.close_cnt();

    chain.ref(s_data, 4, vif::kNop, vif::unpack(vif::UnpackFormat::V4_32, 4, 0));
    chain.mpg_upload(0, s_program);
    chain.end(vif::kNop, vif::mscal(0));

    EMBER_CHECK_EQ(chain.used(), 1u + 4u + 1u + 2u + 1u);

    // The DIRECT counts the packet; the CNT's QWC too.
    EMBER_CHECK_EQ(s_buffer[1].dw[0] & 0xFFFFu, u64{ 3 });
    EMBER_CHECK_EQ(s_buffer[1].sw[3], vif::direct(3));
    EMBER_CHECK_EQ(s_buffer[0].dw[0] & 0xFFFFu, u64{ 0 });

    // The MPGs: 256 instructions (128 qwords) at 0, then 44 (22 qwords) at 256.
    EMBER_CHECK_EQ(s_buffer[6].dw[0] & 0xFFFFu, u64{ 128 });
    EMBER_CHECK_EQ(s_buffer[6].sw[3], vif::mpg(256, 0));
    EMBER_CHECK_EQ(s_buffer[7].dw[0] & 0xFFFFu, u64{ 22 });
    EMBER_CHECK_EQ(s_buffer[7].sw[3], vif::mpg(44, 256));

    // gpu_decode's trail walks every tag to the END and finds its MSCAL.
    debug::gpu::ChainTrail trail;
    debug::gpu::walk_chain_trail(words_of(chain.written()), 0x00200000u, chain.used() - 1, debug::gpu::kMaxTrailTags,
                                 trail);
    EMBER_CHECK(trail.stopped == nullptr);
    EMBER_CHECK_EQ(trail.walked, 6u);

    chain.reset();
    EMBER_CHECK_EQ(chain.used(), 0u);
}
