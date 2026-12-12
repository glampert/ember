// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: gs_registers_tests.cpp
// Brief: The GS register encoders (engine/ps2/gfx/gs/registers.hpp) and the capture pixel
//        conversions (pixels.hpp) on both platforms: values assembled by hand from the GS
//        manual's bit tables, and the cases ps2sdk's macros get wrong (an ABE given as a
//        conditional, DIMX's signed entries).
// ================================================================================================

#include "ember/engine/ps2/gfx/gs/pixels.hpp"
#include "ember/engine/ps2/gfx/gs/registers.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;
using namespace ember::gfx;

namespace
{

// A run-time value the compiler cannot fold (testing.md: constant operands fold at compile time).
template<typename T>
T opaque(T value)
{
    volatile T copy = value;
    return copy;
}

} // namespace

EMBER_TEST(GsRegisters, ContextAddresses)
{
    EMBER_CHECK_EQ(static_cast<u32>(gs::in_context(gs::Reg::Frame, gs::Context::First)), 0x4Cu);
    EMBER_CHECK_EQ(static_cast<u32>(gs::in_context(gs::Reg::Frame, gs::Context::Second)), 0x4Du);
    EMBER_CHECK_EQ(static_cast<u32>(gs::in_context(gs::Reg::Tex0, gs::Context::Second)), 0x07u);
    EMBER_CHECK_EQ(static_cast<u32>(gs::in_context(gs::Reg::Test, gs::Context::Second)), 0x48u);
    EMBER_CHECK_EQ(static_cast<u32>(gs::in_context(gs::Reg::Zbuf, gs::Context::Second)), 0x4Fu);
}

EMBER_TEST(GsRegisters, Prim)
{
    // Gouraud blended triangles: TRIANGLE 3, IIP bit 3, ABE bit 6.
    EMBER_CHECK_EQ(gs::prim({ .type = gs::PrimType::Triangle, .shading = gs::Shading::Gouraud, .blend = true }),
                   u64{ 0x4B });

    // A textured sprite in UV: SPRITE 6, TME bit 4, FST bit 8, context 2 bit 9.
    EMBER_CHECK_EQ(gs::prim({ .type = gs::PrimType::Sprite,
                              .textured = true,
                              .coords = gs::TexCoords::Uv,
                              .context = gs::Context::Second }),
                   u64{ 0x316 });

    // VU_GS_PRIM's unparenthesized arguments read `blended ? 1 : 0` as `blended ? 1 : (0 << 6)`
    // and never blended (ps2-platform.md). A conditional must set ABE.
    const bool blended = opaque(true);
    EMBER_CHECK_EQ(gs::prim({ .blend = blended ? true : false }) & (u64{ 1 } << 6), u64{ 1 } << 6);
    EMBER_CHECK_EQ(gs::prim({ .fog = true, .antialias = true, .fix_fragment = true }), u64{ 3 | 0x20 | 0x80 | 0x400 });
}

EMBER_TEST(GsRegisters, VertexRegisters)
{
    EMBER_CHECK_EQ(gs::rgbaq(0x80, 0x40, 0x20, 0x10), u64{ 0x3F80000010204080 });
    EMBER_CHECK_EQ(gs::rgbaq(1, 2, 3, 4, 0x40000000u), u64{ 0x4000000004030201 });
    EMBER_CHECK_EQ(gs::xyz(0x8000, 0x8010, 7), u64{ 0x0000000780108000 });
    EMBER_CHECK_EQ(gs::xyzf(0x8000, 0x8010, 0xFFFFFF, 0xAB), u64{ 0xABFFFFFF80108000 });
    EMBER_CHECK_EQ(gs::uv(0x3FFF, 8), u64{ 0x00083FFF });
    EMBER_CHECK_EQ(gs::st(0x3F800000u, 0x40000000u), u64{ 0x400000003F800000 });
    EMBER_CHECK_EQ(gs::to_fixed_12_4(opaque(2048u)), 0x8000u);
}

EMBER_TEST(GsRegisters, Environment)
{
    EMBER_CHECK_EQ(gs::xyoffset(0x6C00, 0x7900), u64{ 0x0000790000006C00 });
    EMBER_CHECK_EQ(gs::scissor(0, 639, 0, 447), u64{ 0x01BF0000027F0000 });

    // FBP 70 pages, FBW 10, PSMCT16 (2) at bit 24, FBMSK at 32.
    EMBER_CHECK_EQ(gs::frame(70, 10, gs::Psm::Ct16, 0), u64{ 0x020A0046 });
    EMBER_CHECK_EQ(gs::frame(0, 10, gs::Psm::Ct32, 0xFF000000u), u64{ 0xFF000000000A0000 });

    // ZBUF keeps the Z format's low nibble: PSMZ16S (0x3A) is 0xA, PSMZ32 (0x30) 0.
    EMBER_CHECK_EQ(gs::zbuf(280, gs::Psm::Z16S, false), u64{ 0x0A000118 });
    EMBER_CHECK_EQ(gs::zbuf(280, gs::Psm::Z32, true), u64{ 0x100000118 });
    EMBER_CHECK_EQ(gs::zbuf(1, gs::Psm::Z16, false), u64{ 0x02000001 });

    // TEST always has ZTE (bit 16); ATST ALWAYS is 1 at bit 1, ZTST GEQUAL 2 at bit 17.
    EMBER_CHECK_EQ(gs::test({}), u64{ 0x30002 });
    EMBER_CHECK_EQ(gs::test({ .depth = gs::ZTest::GEqual }), u64{ 0x50002 });
    EMBER_CHECK_EQ(gs::test({ .alpha_test = true,
                              .alpha_method = gs::ATest::Greater,
                              .alpha_ref = 0x40,
                              .alpha_fail = gs::AFail::FbOnly,
                              .depth = gs::ZTest::Greater }),
                   u64{ 1 | (6 << 1) | (0x40 << 4) | (1 << 12) | (1 << 16) | (3 << 17) });

    // (Cs - Cd) * As + Cd: A 0, B 1, C 0, D 1, FIX 0x80.
    EMBER_CHECK_EQ(gs::kAlphaStraight, u64{ 0x0000008000000044 });

    EMBER_CHECK_EQ(gs::dthe(opaque(true)), u64{ 1 });
    EMBER_CHECK_EQ(gs::colclamp(true) | gs::prmodecont(true) | gs::pabe(false) | gs::fba(true), u64{ 1 });
    EMBER_CHECK_EQ(gs::fogcol(1, 2, 3), u64{ 0x030201 });
}

EMBER_TEST(GsRegisters, DitherMatrixKeepsSigns)
{
    // libdraw's matrix as 3-bit two's complement nibbles, row by row: GS_SET_DIMX masks each entry
    // with 0x3, so -4 became 0 and -1 became 3 (a brightening bias).
    EMBER_CHECK_EQ(gs::dimx(gs::kDitherMatrix), u64{ 0x6071243571603524 });

    constexpr s8 kExtremes[4][4] = { { -4, 3, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, -1 } };
    EMBER_CHECK_EQ(gs::dimx(kExtremes), u64{ 0x7000000000000034 });
}

EMBER_TEST(GsRegisters, Textures)
{
    const u64 expected = u64{ 0x1000 } | (u64{ 8 } << 14) | (u64{ 0x13 } << 20) | (u64{ 9 } << 26) | (u64{ 8 } << 30) |
                         (u64{ 1 } << 34) | (u64{ 1 } << 35) | (u64{ 0x2000 } << 37) | (u64{ 0xA } << 51) |
                         (u64{ 1 } << 55) | (u64{ 3 } << 56) | (u64{ 1 } << 61);
    EMBER_CHECK_EQ(gs::tex0({ .block = 0x1000,
                              .width_64 = 8,
                              .psm = gs::Psm::T8,
                              .width_log2 = 9,
                              .height_log2 = 8,
                              .rgba = true,
                              .function = gs::TexFunction::Decal,
                              .clut_block = 0x2000,
                              .clut_psm = gs::Psm::Ct16S,
                              .csm2 = true,
                              .clut_offset = 3,
                              .clut_load = gs::ClutLoad::Load }),
                   expected);

    // LCM 1, MXL 2, MMAG linear, MMIN LinearMipLinear (5), MTBA, L 1, K -1.0 (7.4: -16 in 12 bits).
    EMBER_CHECK_EQ(gs::tex1({ .fixed_lod = true,
                              .max_level = 2,
                              .mag = gs::MagFilter::Linear,
                              .min = gs::MinFilter::LinearMipLinear,
                              .auto_mip_base = true,
                              .l = 1,
                              .k = opaque(-16) }),
                   u64{ 1 | (2 << 2) | (1 << 5) | (5 << 6) | (1 << 9) | (1 << 19) } | (u64{ 0xFF0 } << 32));

    EMBER_CHECK_EQ(gs::clamp(gs::Wrap::Clamp, gs::Wrap::RegionRepeat, 1, 2, 3, 4),
                   u64{ 1 | (3 << 2) | (1 << 4) | (2 << 14) | (3 << 24) } | (u64{ 4 } << 34));
    EMBER_CHECK_EQ(gs::texa(0x80, true, 0x40), u64{ 0x80 | 0x8000 } | (u64{ 0x40 } << 32));
}

EMBER_TEST(GsRegisters, Transfers)
{
    EMBER_CHECK_EQ(gs::bitbltbuf(0x100, 10, gs::Psm::Ct32, 0x2000, 8, gs::Psm::T8),
                   u64{ 0x100 | (10 << 16) } | (u64{ 0x2000 } << 32) | (u64{ 8 } << 48) | (u64{ 0x13 } << 56));
    EMBER_CHECK_EQ(gs::trxpos(0, 64, 5, 6), u64{ 64 << 16 } | (u64{ 5 } << 32) | (u64{ 6 } << 48));
    EMBER_CHECK_EQ(gs::trxpos(0, 0, 0, 0, gs::TransferOrder::LowerRight), u64{ 3 } << 59);
    EMBER_CHECK_EQ(gs::trxreg(640, 64), u64{ 640 } | (u64{ 64 } << 32));
    EMBER_CHECK_EQ(gs::trxdir(gs::TransferDir::LocalToHost), u64{ 1 });
    EMBER_CHECK_EQ(gs::signal(0x12345678u, 0xFFFFFFFFu), u64{ 0xFFFFFFFF12345678 });
}

EMBER_TEST(GsRegisters, Privileged)
{
    // The flicker filter's merge: EN1, EN2, CRTMD 1, MMOD 1, ALP 0x70.
    EMBER_CHECK_EQ(
        gs::pmode(true, true, gs::MergeAlpha::Constant, gs::OutputAlpha::Circuit1, gs::BlendTarget::Circuit2, 0x70),
        u64{ 0x7027 });
    // Circuit 2 alone, AMOD 1, ALP 0x80.
    EMBER_CHECK_EQ(
        gs::pmode(false, true, gs::MergeAlpha::Circuit1, gs::OutputAlpha::Circuit2, gs::BlendTarget::Circuit2, 0x80),
        u64{ 0x8046 });

    EMBER_CHECK_EQ(gs::smode2(true, false), u64{ 1 });
    EMBER_CHECK_EQ(gs::smode2(true, true), u64{ 3 });

    // The SDK debug screen's DISPLAY value (also engine/ps2/debug/screen.cpp's check): MAGH 4x and
    // MAGV 2x, 2560 clocks by 448 lines.
    EMBER_CHECK_EQ(gs::display(636, 50, 4, 2, 2560, 448), u64{ 0x001BF9FF0983227C });

    EMBER_CHECK_EQ(gs::dispfb(70, 10, gs::Psm::Ct16, 0, 1), u64{ 70 | (10 << 9) | (2 << 15) } | (u64{ 1 } << 43));
    EMBER_CHECK_EQ(gs::bgcolor(0x10, 0x20, 0x30), u64{ 0x302010 });
    EMBER_CHECK_EQ(gs::busdir(true), u64{ 1 });
    EMBER_CHECK_EQ(gs::kImrAllMasked, u64{ 0x7F00 });
}

EMBER_TEST(GsRegisters, ClutReorder)
{
    // CSM1 swaps the middle two 8-entry blocks of every 32-entry group; its own inverse.
    EMBER_CHECK_EQ(gs::csm1_index(opaque(7u)), 7u);
    EMBER_CHECK_EQ(gs::csm1_index(opaque(8u)), 16u);
    EMBER_CHECK_EQ(gs::csm1_index(opaque(16u)), 8u);
    EMBER_CHECK_EQ(gs::csm1_index(opaque(24u)), 24u);
    EMBER_CHECK_EQ(gs::csm1_index(opaque(40u)), 48u);
    EMBER_CHECK_EQ(gs::csm1_index(opaque(255u)), 255u);

    for (u32 i = 0; i < 256; ++i)
    {
        EMBER_CHECK_EQ(gs::csm1_index(gs::csm1_index(i)), i);
    }
}

EMBER_TEST(GsPixels, ToRgb8)
{
    // PSMCT32: R, G, B, A bytes; alpha dropped.
    const u8 ct32[8] = { 1, 2, 3, 0x80, 0xFF, 0x10, 0x20, 0 };
    u8 out[6] = {};
    gs::pixels_to_rgb8(gs::Psm::Ct32, ct32, out, 2);
    EMBER_CHECK(out[0] == 1 && out[1] == 2 && out[2] == 3 && out[3] == 0xFF && out[4] == 0x10 && out[5] == 0x20);

    // PSMCT16: R in bits 0-4, G 5-9, B 10-14; 31 expands to 255, 16 to 132, 1 to 8.
    const u16 white = 0x7FFF;
    const u16 mixed = static_cast<u16>(31 | (16 << 5) | (1 << 10));
    const u8 ct16[4] = { static_cast<u8>(white & 0xFF), static_cast<u8>(white >> 8), static_cast<u8>(mixed & 0xFF),
                         static_cast<u8>(mixed >> 8) };
    gs::pixels_to_rgb8(gs::Psm::Ct16S, ct16, out, 2);
    EMBER_CHECK(out[0] == 255 && out[1] == 255 && out[2] == 255);
    EMBER_CHECK_EQ(out[3], u8{ 255 });
    EMBER_CHECK_EQ(out[4], u8{ 132 });
    EMBER_CHECK_EQ(out[5], u8{ 8 });

    EMBER_CHECK_EQ(gs::expand_5_bits(opaque(0u)), u8{ 0 });
    EMBER_CHECK_EQ(gs::bytes_per_pixel(gs::Psm::Ct16), 2u);
}
