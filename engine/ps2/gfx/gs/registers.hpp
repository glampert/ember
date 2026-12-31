// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: registers.hpp
// Brief: GS register encoders (rendering.md §1.1): constexpr functions over typed fields, in
//        place of ps2sdk's GS_SET_* macros. Host-safe: no SDK header, shared with the host tests.
//
// Every field is masked to its width, and a value that does not fit is an EMBER_ASSERT in Debug:
// a mask alone would hide the bug (ps2sdk's GS_SET_DIMX masks signed entries with 0x3 and
// brightens the dither; VU_GS_PRIM's unparenthesized arguments lost ABE). Flags are typed enums,
// bools or designated-initializer structs, never bare ints. TEST always sets ZTE: ZTE 0 is
// prohibited on hardware though PCSX2 tolerates it (gs-renderer.md).
//
// Bit layouts are the GS User's Manual's (section 7, the general purpose and privileged
// registers), checked against hand-assembled values in engine/tests/unit/gfx/gs_registers_tests.cpp.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/types.hpp"

namespace ember::gfx::gs
{

// ------------------------------------------------------------------------------------------------
// Register addresses (A+D) and pixel storage modes

// The general purpose registers' A+D addresses. Registers that exist once per drawing context
// are named by context 1's address; in_context() gives context 2's.
enum class Reg : u8
{
    Prim = 0x00,
    Rgbaq = 0x01,
    St = 0x02,
    Uv = 0x03,
    Xyzf2 = 0x04,
    Xyz2 = 0x05,
    Tex0 = 0x06,
    Clamp = 0x08,
    Fog = 0x0A,
    Xyzf3 = 0x0C,
    Xyz3 = 0x0D,
    Tex1 = 0x14,
    Tex2 = 0x16,
    XyOffset = 0x18,
    PrModeCont = 0x1A,
    PrMode = 0x1B,
    TexClut = 0x1C,
    ScanMsk = 0x22,
    MipTbp1 = 0x34,
    MipTbp2 = 0x36,
    Texa = 0x3B,
    FogCol = 0x3D,
    TexFlush = 0x3F,
    Scissor = 0x40,
    Alpha = 0x42,
    Dimx = 0x44,
    Dthe = 0x45,
    ColClamp = 0x46,
    Test = 0x47,
    Pabe = 0x49,
    Fba = 0x4A,
    Frame = 0x4C,
    Zbuf = 0x4E,
    BitBltBuf = 0x50,
    TrxPos = 0x51,
    TrxReg = 0x52,
    TrxDir = 0x53,
    HwReg = 0x54,
    Signal = 0x60,
    Finish = 0x61,
    Label = 0x62,
    Nop = 0x7F,
};

enum class Context : u8
{
    First = 0,
    Second = 1,
};

namespace detail
{

constexpr bool has_context_pair(Reg reg)
{
    switch (reg)
    {
    case Reg::Tex0:
    case Reg::Clamp:
    case Reg::Tex1:
    case Reg::Tex2:
    case Reg::XyOffset:
    case Reg::MipTbp1:
    case Reg::MipTbp2:
    case Reg::Scissor:
    case Reg::Alpha:
    case Reg::Test:
    case Reg::Fba:
    case Reg::Frame:
    case Reg::Zbuf: return true;
    default: return false;
    }
}

} // namespace detail

// A per-context register's address in the given context (TEST_2 is TEST_1 + 1, and so on).
constexpr Reg in_context(Reg reg, Context context)
{
    EMBER_ASSERT(detail::has_context_pair(reg) || context == Context::First);
    return static_cast<Reg>(static_cast<u8>(reg) + static_cast<u8>(context));
}

// Pixel storage modes. The Z formats are the 0x3? codes; ZBUF stores only their low nibble.
enum class Psm : u8
{
    Ct32 = 0x00,
    Ct24 = 0x01,
    Ct16 = 0x02,
    Ct16S = 0x0A,
    T8 = 0x13,
    T4 = 0x14,
    T8H = 0x1B,
    T4HL = 0x24,
    T4HH = 0x2C,
    Z32 = 0x30,
    Z24 = 0x31,
    Z16 = 0x32,
    Z16S = 0x3A,
};

constexpr bool is_depth_psm(Psm psm)
{
    return psm == Psm::Z32 || psm == Psm::Z24 || psm == Psm::Z16 || psm == Psm::Z16S;
}

// VRAM geometry: 4 MiB in 512 pages of 8 KiB, each page 32 blocks of 256 bytes. FRAME, ZBUF and
// DISPFB address pages; BITBLTBUF, TEX0 and the CLUT address blocks.
constexpr u32 kVramPages = 512;
constexpr u32 kBlocksPerPage = 32;
constexpr u32 kVramBlocks = kVramPages * kBlocksPerPage;
constexpr u32 kPageBytes = 8192;
constexpr u32 kBlockBytes = 256;

// The drawing window is 4096 x 4096 in 12.4 fixed point; the picture is centred on (2048, 2048).
constexpr u32 kWindowCenter = 2048;

constexpr u32 to_fixed_12_4(u32 pixels)
{
    return pixels << 4;
}

// ------------------------------------------------------------------------------------------------
// Field packing

namespace detail
{

// value in the low `bits`, at `shift`. A value that does not fit is a caller's bug.
constexpr u64 field(u64 value, u32 bits, u32 shift)
{
    const u64 mask = bits >= 64 ? ~u64{ 0 } : ((u64{ 1 } << bits) - 1u);
    EMBER_ASSERT((value & ~mask) == 0);
    return (value & mask) << shift;
}

// A signed value in a two's complement field of `bits`.
constexpr u64 signed_field(s32 value, u32 bits, u32 shift)
{
    EMBER_ASSERT(value >= -(1 << (bits - 1)) && value < (1 << (bits - 1)));
    const u64 mask = (u64{ 1 } << bits) - 1u;
    return (static_cast<u64>(static_cast<u32>(value)) & mask) << shift;
}

constexpr u64 bit(bool value, u32 shift)
{
    return static_cast<u64>(value ? 1u : 0u) << shift;
}

} // namespace detail

// ------------------------------------------------------------------------------------------------
// Drawing primitives and vertices

enum class PrimType : u8
{
    Point = 0,
    Line = 1,
    LineStrip = 2,
    Triangle = 3,
    TriangleStrip = 4,
    TriangleFan = 5,
    Sprite = 6,
};

enum class Shading : u8
{
    Flat = 0,
    Gouraud = 1,
};

enum class TexCoords : u8
{
    Stq = 0, // ST and Q (perspective)
    Uv = 1,  // UV in texels, 10.4 fixed point
};

// PRIM: designated initializers name every flag at the call site
// (prim({ .type = PrimType::Sprite, .textured = true, .coords = TexCoords::Uv })).
struct Prim
{
    PrimType type = PrimType::Triangle;
    Shading shading = Shading::Flat;
    bool textured = false;
    bool fog = false;
    bool blend = false;
    bool antialias = false;
    TexCoords coords = TexCoords::Stq;
    Context context = Context::First;
    bool fix_fragment = false; // FIX: fragment value control (alpha blending of PRIM sprites)
};

constexpr u64 prim(const Prim& p)
{
    return detail::field(static_cast<u64>(p.type), 3, 0) | detail::field(static_cast<u64>(p.shading), 1, 3) |
           detail::bit(p.textured, 4) | detail::bit(p.fog, 5) | detail::bit(p.blend, 6) | detail::bit(p.antialias, 7) |
           detail::field(static_cast<u64>(p.coords), 1, 8) | detail::field(static_cast<u64>(p.context), 1, 9) |
           detail::bit(p.fix_fragment, 10);
}

// Q defaults to 1.0f's bits: the EE rounds float constants toward zero, so Q is passed as bits.
constexpr u32 kQOne = 0x3F800000u;

constexpr u64 rgbaq(u8 r, u8 g, u8 b, u8 a, u32 q_bits = kQOne)
{
    return detail::field(r, 8, 0) | detail::field(g, 8, 8) | detail::field(b, 8, 16) | detail::field(a, 8, 24) |
           detail::field(q_bits, 32, 32);
}

constexpr u64 st(u32 s_bits, u32 t_bits)
{
    return detail::field(s_bits, 32, 0) | detail::field(t_bits, 32, 32);
}

// Texel coordinates in 10.4 fixed point.
constexpr u64 uv(u32 u, u32 v)
{
    return detail::field(u, 14, 0) | detail::field(v, 14, 16);
}

// Window coordinates in 12.4 fixed point.
constexpr u64 xyz(u32 x, u32 y, u32 z)
{
    return detail::field(x, 16, 0) | detail::field(y, 16, 16) | detail::field(z, 32, 32);
}

constexpr u64 xyzf(u32 x, u32 y, u32 z, u8 fog)
{
    return detail::field(x, 16, 0) | detail::field(y, 16, 16) | detail::field(z, 24, 32) | detail::field(fog, 8, 56);
}

// ------------------------------------------------------------------------------------------------
// Drawing environment

// The drawing window's origin in 12.4 fixed point.
constexpr u64 xyoffset(u32 x, u32 y)
{
    return detail::field(x, 16, 0) | detail::field(y, 16, 32);
}

// Inclusive pixel bounds in the frame buffer.
constexpr u64 scissor(u32 x0, u32 x1, u32 y0, u32 y1)
{
    return detail::field(x0, 11, 0) | detail::field(x1, 11, 16) | detail::field(y0, 11, 32) | detail::field(y1, 11, 48);
}

// FBP in pages, FBW in 64-pixel units, FBMSK the bits not written (the 32-bit layout, CT16 too).
// A Z format is allowed: drawing into a depth buffer as colour.
constexpr u64 frame(u32 page, u32 width_64, Psm psm, u32 mask)
{
    return detail::field(page, 9, 0) | detail::field(width_64, 6, 16) | detail::field(static_cast<u64>(psm), 6, 24) |
           detail::field(mask, 32, 32);
}

// ZBP in pages; psm is a Z format, of the frame buffer's group (gs-renderer.md). mask: no writes.
constexpr u64 zbuf(u32 page, Psm psm, bool mask)
{
    EMBER_ASSERT(is_depth_psm(psm));
    return detail::field(page, 9, 0) | detail::field(static_cast<u64>(psm) & 0xFu, 4, 24) | detail::bit(mask, 32);
}

enum class ATest : u8
{
    Never = 0,
    Always = 1,
    Less = 2,
    LEqual = 3,
    Equal = 4,
    GEqual = 5,
    Greater = 6,
    NotEqual = 7,
};

enum class AFail : u8
{
    Keep = 0,    // neither frame nor depth written
    FbOnly = 1,  // the frame buffer only
    ZbOnly = 2,  // the depth buffer only
    RgbOnly = 3, // the frame buffer's RGB only
};

// No separate depth enable: a disabled depth test is ZTest::Always.
enum class ZTest : u8
{
    Never = 0,
    Always = 1,
    GEqual = 2,
    Greater = 3,
};

struct Test
{
    bool alpha_test = false;
    ATest alpha_method = ATest::Always;
    u8 alpha_ref = 0;
    AFail alpha_fail = AFail::Keep;
    bool dest_alpha_test = false;
    bool dest_alpha_mode = false; // DATMD: pass pixels whose destination alpha is 1 (else 0)
    ZTest depth = ZTest::Always;
};

// ZTE is always 1 (GS manual: ZTE 0 is prohibited).
constexpr u64 test(const Test& t)
{
    return detail::bit(t.alpha_test, 0) | detail::field(static_cast<u64>(t.alpha_method), 3, 1) |
           detail::field(t.alpha_ref, 8, 4) | detail::field(static_cast<u64>(t.alpha_fail), 2, 12) |
           detail::bit(t.dest_alpha_test, 14) | detail::bit(t.dest_alpha_mode, 15) | detail::bit(true, 16) |
           detail::field(static_cast<u64>(t.depth), 2, 17);
}

// ALPHA: (A - B) * C + D, C a scalar alpha (gs-renderer.md: never a colour). 0x80 is 1.0.
enum class BlendColor : u8
{
    Source = 0,
    Dest = 1,
    Zero = 2,
};

enum class BlendAlpha : u8
{
    Source = 0,
    Dest = 1,
    Fixed = 2,
};

constexpr u64 alpha(BlendColor a, BlendColor b, BlendAlpha c, BlendColor d, u8 fixed)
{
    return detail::field(static_cast<u64>(a), 2, 0) | detail::field(static_cast<u64>(b), 2, 2) |
           detail::field(static_cast<u64>(c), 2, 4) | detail::field(static_cast<u64>(d), 2, 6) |
           detail::field(fixed, 8, 32);
}

// The usual (Cs - Cd) * As + Cd.
constexpr u64 kAlphaStraight = alpha(BlendColor::Source, BlendColor::Dest, BlendAlpha::Source, BlendColor::Dest, 0x80);

constexpr u64 dthe(bool enable)
{
    return detail::bit(enable, 0);
}

// The 4x4 ordered dither matrix, 3-bit signed entries (-4..3) row by row (GS manual: DIMX).
constexpr u64 dimx(const s8 (&matrix)[4][4])
{
    u64 packed = 0;
    for (u32 row = 0; row < 4; ++row)
    {
        for (u32 column = 0; column < 4; ++column)
        {
            packed |= detail::signed_field(matrix[row][column], 3, (row * 4 + column) * 4);
        }
    }
    return packed;
}

// libdraw's matrix, with its signs kept (GS_SET_DIMX's 0x3 mask is what dropped them).
constexpr s8 kDitherMatrix[4][4] = {
    { -4, 2, -3, 3 },
    { 0, -2, 1, -1 },
    { -3, 3, -4, 2 },
    { 1, -1, 0, -2 },
};

constexpr u64 colclamp(bool clamp)
{
    return detail::bit(clamp, 0);
}

// 1: primitive attributes from PRIM; 0: from PRMODE.
constexpr u64 prmodecont(bool from_prim)
{
    return detail::bit(from_prim, 0);
}

constexpr u64 pabe(bool enable)
{
    return detail::bit(enable, 0);
}

constexpr u64 fba(bool set_alpha_msb)
{
    return detail::bit(set_alpha_msb, 0);
}

constexpr u64 fogcol(u8 r, u8 g, u8 b)
{
    return detail::field(r, 8, 0) | detail::field(g, 8, 8) | detail::field(b, 8, 16);
}

// ------------------------------------------------------------------------------------------------
// Textures

enum class TexFunction : u8
{
    Modulate = 0,
    Decal = 1,
    Highlight = 2,
    Highlight2 = 3,
};

enum class ClutLoad : u8
{
    Keep = 0,
    Load = 1,
    LoadCbp0 = 2,
    LoadCbp1 = 3,
    CompareCbp0 = 4,
    CompareCbp1 = 5,
};

// TEX0: TBP and CBP in blocks, TBW in 64 texels (even for PSMT8/PSMT4), TW/TH as log2.
struct Tex0
{
    u32 block = 0;
    u32 width_64 = 1;
    Psm psm = Psm::Ct32;
    u32 width_log2 = 0;
    u32 height_log2 = 0;
    bool rgba = true; // TCC: texture alpha used (else RGB only)
    TexFunction function = TexFunction::Modulate;
    u32 clut_block = 0;
    Psm clut_psm = Psm::Ct32;
    bool csm2 = false; // CSM: CSM2 (else CSM1, with its middle-block swap)
    u32 clut_offset = 0;
    ClutLoad clut_load = ClutLoad::Keep;
};

constexpr u64 tex0(const Tex0& t)
{
    EMBER_ASSERT(t.width_log2 <= 10 && t.height_log2 <= 10);
    EMBER_ASSERT(t.clut_psm == Psm::Ct32 || t.clut_psm == Psm::Ct16 || t.clut_psm == Psm::Ct16S);
    return detail::field(t.block, 14, 0) | detail::field(t.width_64, 6, 14) |
           detail::field(static_cast<u64>(t.psm), 6, 20) | detail::field(t.width_log2, 4, 26) |
           detail::field(t.height_log2, 4, 30) | detail::bit(t.rgba, 34) |
           detail::field(static_cast<u64>(t.function), 2, 35) | detail::field(t.clut_block, 14, 37) |
           detail::field(static_cast<u64>(t.clut_psm), 4, 51) | detail::bit(t.csm2, 55) |
           detail::field(t.clut_offset, 5, 56) | detail::field(static_cast<u64>(t.clut_load), 3, 61);
}

enum class MagFilter : u8
{
    Nearest = 0,
    Linear = 1,
};

enum class MinFilter : u8
{
    Nearest = 0,
    Linear = 1,
    NearestMipNearest = 2,
    NearestMipLinear = 3,
    LinearMipNearest = 4,
    LinearMipLinear = 5,
};

struct Tex1
{
    bool fixed_lod = false; // LCM: LOD = K (else log2(1/Q) + K)
    u32 max_level = 0;      // MXL
    MagFilter mag = MagFilter::Nearest;
    MinFilter min = MinFilter::Nearest;
    bool auto_mip_base = false; // MTBA
    u32 l = 0;
    s32 k = 0; // 7.4 fixed point, signed
};

constexpr u64 tex1(const Tex1& t)
{
    return detail::bit(t.fixed_lod, 0) | detail::field(t.max_level, 3, 2) |
           detail::field(static_cast<u64>(t.mag), 1, 5) | detail::field(static_cast<u64>(t.min), 3, 6) |
           detail::bit(t.auto_mip_base, 9) | detail::field(t.l, 2, 19) | detail::signed_field(t.k, 12, 32);
}

// MIPTBP1 (levels 1-3) or MIPTBP2 (levels 4-6): each level's TBP in blocks and TBW in 64 texels.
constexpr u64 miptbp(const u32 (&blocks)[3], const u32 (&widths_64)[3])
{
    return detail::field(blocks[0], 14, 0) | detail::field(widths_64[0], 6, 14) | detail::field(blocks[1], 14, 20) |
           detail::field(widths_64[1], 6, 34) | detail::field(blocks[2], 14, 40) | detail::field(widths_64[2], 6, 54);
}

enum class Wrap : u8
{
    Repeat = 0,
    Clamp = 1,
    RegionClamp = 2,
    RegionRepeat = 3,
};

constexpr u64 clamp(Wrap s, Wrap t, u32 min_u = 0, u32 max_u = 0, u32 min_v = 0, u32 max_v = 0)
{
    return detail::field(static_cast<u64>(s), 2, 0) | detail::field(static_cast<u64>(t), 2, 2) |
           detail::field(min_u, 10, 4) | detail::field(max_u, 10, 14) | detail::field(min_v, 10, 24) |
           detail::field(max_v, 10, 34);
}

// TEXA: the alpha RGB24 and RGBA16 texels expand to.
constexpr u64 texa(u8 alpha0, bool rgb_black_is_transparent, u8 alpha1)
{
    return detail::field(alpha0, 8, 0) | detail::bit(rgb_black_is_transparent, 15) | detail::field(alpha1, 8, 32);
}

constexpr u64 texflush()
{
    return 0;
}

// ------------------------------------------------------------------------------------------------
// Transfers

// SBP and DBP in blocks, widths in 64 pixels.
constexpr u64 bitbltbuf(u32 source_block, u32 source_width_64, Psm source_psm, u32 dest_block, u32 dest_width_64,
                        Psm dest_psm)
{
    return detail::field(source_block, 14, 0) | detail::field(source_width_64, 6, 16) |
           detail::field(static_cast<u64>(source_psm), 6, 24) | detail::field(dest_block, 14, 32) |
           detail::field(dest_width_64, 6, 48) | detail::field(static_cast<u64>(dest_psm), 6, 56);
}

// The pixel order of a LOCAL->LOCAL transfer that overlaps itself; 0 elsewhere.
enum class TransferOrder : u8
{
    UpperLeft = 0,
    LowerLeft = 1,
    UpperRight = 2,
    LowerRight = 3,
};

constexpr u64 trxpos(u32 source_x, u32 source_y, u32 dest_x, u32 dest_y, TransferOrder order = TransferOrder::UpperLeft)
{
    return detail::field(source_x, 11, 0) | detail::field(source_y, 11, 16) | detail::field(dest_x, 11, 32) |
           detail::field(dest_y, 11, 48) | detail::field(static_cast<u64>(order), 2, 59);
}

constexpr u64 trxreg(u32 width, u32 height)
{
    return detail::field(width, 12, 0) | detail::field(height, 12, 32);
}

enum class TransferDir : u8
{
    HostToLocal = 0,
    LocalToHost = 1,
    LocalToLocal = 2,
    None = 3,
};

constexpr u64 trxdir(TransferDir dir)
{
    return detail::field(static_cast<u64>(dir), 2, 0);
}

// ------------------------------------------------------------------------------------------------
// Events

constexpr u64 finish()
{
    return 0;
}

constexpr u64 signal(u32 id, u32 mask)
{
    return detail::field(id, 32, 0) | detail::field(mask, 32, 32);
}

constexpr u64 label(u32 id, u32 mask)
{
    return detail::field(id, 32, 0) | detail::field(mask, 32, 32);
}

// ------------------------------------------------------------------------------------------------
// Privileged registers: write-only (DISPLAY's DY is recomputed, never read back), except CSR

constexpr u32 kPmodeAddress = 0x12000000u;
constexpr u32 kSmode1Address = 0x12000010u;
constexpr u32 kSmode2Address = 0x12000020u;
constexpr u32 kDispfb1Address = 0x12000070u;
constexpr u32 kDisplay1Address = 0x12000080u;
constexpr u32 kDispfb2Address = 0x12000090u;
constexpr u32 kDisplay2Address = 0x120000A0u;
constexpr u32 kBgcolorAddress = 0x120000E0u; // physical: a 64-bit store, not a kseg1 alias
constexpr u32 kCsrAddress = 0x12001000u;
constexpr u32 kImrAddress = 0x12001010u;
constexpr u32 kBusDirAddress = 0x12001040u;

// PMODE's alpha for the merge circuit: circuit 1's pixels or ALP.
enum class MergeAlpha : u8
{
    Circuit1 = 0,
    Constant = 1,
};

// What the merged output's alpha is written from.
enum class OutputAlpha : u8
{
    Circuit1 = 0,
    Circuit2 = 1,
};

// What circuit 1 blends over: circuit 2 or the background colour.
enum class BlendTarget : u8
{
    Circuit2 = 0,
    Background = 1,
};

// CRTMD (bits 2-4) must be 001.
constexpr u64 pmode(bool circuit1, bool circuit2, MergeAlpha merge, OutputAlpha output, BlendTarget target, u8 alp)
{
    return detail::bit(circuit1, 0) | detail::bit(circuit2, 1) | detail::field(1, 3, 2) |
           detail::field(static_cast<u64>(merge), 1, 5) | detail::field(static_cast<u64>(output), 1, 6) |
           detail::field(static_cast<u64>(target), 1, 7) | detail::field(alp, 8, 8);
}

// INT: interlaced; FFMD 1: FRAME (every line each field), 0: FIELD (every other line).
constexpr u64 smode2(bool interlaced, bool frame_mode)
{
    return detail::bit(interlaced, 0) | detail::bit(frame_mode, 1);
}

// FBP in pages, FBW in 64 pixels, the buffer's top-left corner shown.
constexpr u64 dispfb(u32 page, u32 width_64, Psm psm, u32 x, u32 y)
{
    EMBER_ASSERT(!is_depth_psm(psm));
    return detail::field(page, 9, 0) | detail::field(width_64, 6, 9) | detail::field(static_cast<u64>(psm), 5, 15) |
           detail::field(x, 11, 32) | detail::field(y, 11, 43);
}

// DX/DY in video clocks and raster lines; magnifications and sizes as real values (the register
// holds each less one).
constexpr u64 display(u32 dx, u32 dy, u32 mag_h, u32 mag_v, u32 width_vck, u32 height_lines)
{
    EMBER_ASSERT(mag_h >= 1 && mag_v >= 1 && width_vck >= 1 && height_lines >= 1);
    return detail::field(dx, 12, 0) | detail::field(dy, 11, 12) | detail::field(mag_h - 1, 4, 23) |
           detail::field(mag_v - 1, 2, 27) | detail::field(width_vck - 1, 12, 32) |
           detail::field(height_lines - 1, 11, 44);
}

constexpr u64 bgcolor(u8 r, u8 g, u8 b)
{
    return detail::field(r, 8, 0) | detail::field(g, 8, 8) | detail::field(b, 8, 16);
}

// CSR: events read as 1 and are cleared by writing 1.
constexpr u64 kCsrSignal = 1u << 0;
constexpr u64 kCsrFinish = 1u << 1;
constexpr u64 kCsrHsync = 1u << 2;
constexpr u64 kCsrVsync = 1u << 3;
constexpr u64 kCsrEdw = 1u << 4;
constexpr u64 kCsrFlush = 1u << 8;
constexpr u64 kCsrReset = 1u << 9;
constexpr u64 kCsrField = 1u << 13;

// IMR: a set bit masks its event. Bits 13 and 14 must stay set.
constexpr u64 kImrSignal = 1u << 8;
constexpr u64 kImrFinish = 1u << 9;
constexpr u64 kImrHsync = 1u << 10;
constexpr u64 kImrVsync = 1u << 11;
constexpr u64 kImrEdw = 1u << 12;
constexpr u64 kImrReserved = (1u << 13) | (1u << 14);
constexpr u64 kImrAllMasked = kImrSignal | kImrFinish | kImrHsync | kImrVsync | kImrEdw | kImrReserved;

// BUSDIR: 1 turns the host bus around for a LOCAL->HOST transfer.
constexpr u64 busdir(bool gs_to_host)
{
    return detail::bit(gs_to_host, 0);
}

// ------------------------------------------------------------------------------------------------
// CLUTs

// CSM1's reorder: in every 32-entry group the two middle 8-entry blocks swap. Its own inverse.
constexpr u32 csm1_index(u32 index)
{
    return (index & ~0x18u) | ((index & 0x08u) << 1) | ((index & 0x10u) >> 1);
}

} // namespace ember::gfx::gs
