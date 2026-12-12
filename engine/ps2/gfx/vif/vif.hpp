// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: vif.hpp
// Brief: VIFcode encoders (rendering.md §1.3), in place of ps2sdk's VIF_CODE macros. Host-safe:
//        no SDK header, shared with the host tests (and, later, the cooker's own encoder).
//
// A VIFcode is IMMEDIATE (0-15), NUM (16-23), CMD (24-30) and the interrupt bit (31). Counts the
// hardware encodes with 0 for their largest value (MPG's 256 instructions, UNPACK's 256 vectors,
// DIRECT's 65536 qwords) take that real value here and encode it. A value that does not fit is an
// EMBER_ASSERT in Debug, as in gs/registers.hpp.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/types.hpp"

namespace ember::gfx::vif
{

enum class Cmd : u8
{
    Nop = 0x00,
    Stcycl = 0x01,
    Offset = 0x02,
    Base = 0x03,
    Itop = 0x04,
    Stmod = 0x05,
    Mskpath3 = 0x06,
    Mark = 0x07,
    Flushe = 0x10,
    Flush = 0x11,
    Flusha = 0x13,
    Mscal = 0x14,
    Mscalf = 0x15,
    Mscnt = 0x17,
    Stmask = 0x20,
    Strow = 0x30,
    Stcol = 0x31,
    Mpg = 0x4A,
    Direct = 0x50,
    Directhl = 0x51,
    Unpack = 0x60, // ORed with the format, the mask bit (0x10)
};

constexpr u32 code(Cmd cmd, u32 num, u32 immediate)
{
    EMBER_ASSERT(num <= 0xFFu && immediate <= 0xFFFFu);
    return (immediate & 0xFFFFu) | ((num & 0xFFu) << 16) | ((static_cast<u32>(cmd) & 0x7Fu) << 24);
}

constexpr u32 kNop = 0x00000000u;
constexpr u32 kFlushE = 0x10000000u;
constexpr u32 kFlush = 0x11000000u;
constexpr u32 kFlushA = 0x13000000u;

// Raises the VIF interrupt (and stalls VIF1) when the code is processed.
constexpr u32 with_irq(u32 vif_code)
{
    return vif_code | 0x80000000u;
}

// CL and WL: write WL of every CL qwords (skipping or filling the rest).
constexpr u32 stcycl(u32 cycle, u32 write)
{
    EMBER_ASSERT(cycle <= 0xFFu && write <= 0xFFu);
    return code(Cmd::Stcycl, 0, (cycle & 0xFFu) | ((write & 0xFFu) << 8));
}

// The double buffer's base and offset, in qwords of VU1 data memory.
constexpr u32 base(u32 qwords)
{
    EMBER_ASSERT(qwords < 1024);
    return code(Cmd::Base, 0, qwords);
}

constexpr u32 offset(u32 qwords)
{
    EMBER_ASSERT(qwords < 1024);
    return code(Cmd::Offset, 0, qwords);
}

constexpr u32 itop(u32 value)
{
    EMBER_ASSERT(value < 1024);
    return code(Cmd::Itop, 0, value);
}

constexpr u32 mark(u16 value)
{
    return code(Cmd::Mark, 0, value);
}

// PATH3 masked (true) or unmasked. The mask takes effect at the end of the GIF's current packet.
constexpr u32 mskpath3(bool mask)
{
    return code(Cmd::Mskpath3, 0, mask ? 0x8000u : 0u);
}

// Micro memory addresses are in 64-bit instructions.
constexpr u32 mscal(u32 instruction)
{
    EMBER_ASSERT(instruction < 2048);
    return code(Cmd::Mscal, 0, instruction);
}

constexpr u32 mscalf(u32 instruction)
{
    EMBER_ASSERT(instruction < 2048);
    return code(Cmd::Mscalf, 0, instruction);
}

constexpr u32 mscnt()
{
    return code(Cmd::Mscnt, 0, 0);
}

// The largest MPG: 256 instructions (NUM 0).
constexpr u32 kMaxMpgInstructions = 256;

// Loads `instructions` 64-bit instructions (1-256) at `address`; the data follows, whole qwords.
constexpr u32 mpg(u32 instructions, u32 address)
{
    EMBER_ASSERT(instructions >= 1 && instructions <= kMaxMpgInstructions && address < 2048);
    return code(Cmd::Mpg, instructions & 0xFFu, address);
}

// The largest DIRECT: 65536 qwords (IMMEDIATE 0).
constexpr u32 kMaxDirectQwords = 65536;

// `qwords` (1-65536) of GIF packet follow, sent over PATH2.
constexpr u32 direct(u32 qwords)
{
    EMBER_ASSERT(qwords >= 1 && qwords <= kMaxDirectQwords);
    return code(Cmd::Direct, 0, qwords & 0xFFFFu);
}

// DIRECT that does not interrupt a PATH3 IMAGE transfer.
constexpr u32 directhl(u32 qwords)
{
    EMBER_ASSERT(qwords >= 1 && qwords <= kMaxDirectQwords);
    return code(Cmd::Directhl, 0, qwords & 0xFFFFu);
}

// UNPACK's VN/VL: S (scalar), V2, V3, V4 by 32, 16 or 8 bits, and V4-5 (RGBA 5551).
enum class UnpackFormat : u8
{
    S32 = 0x0,
    S16 = 0x1,
    S8 = 0x2,
    V2_32 = 0x4,
    V2_16 = 0x5,
    V2_8 = 0x6,
    V3_32 = 0x8,
    V3_16 = 0x9,
    V3_8 = 0xA,
    V4_32 = 0xC,
    V4_16 = 0xD,
    V4_8 = 0xE,
    V4_5 = 0xF,
};

// Absolute addresses, or relative to the double buffer's current half (TOPS).
enum class UnpackAddress : u8
{
    Absolute,
    AddTops,
};

// How 8- and 16-bit elements widen to 32.
enum class UnpackExtend : u8
{
    Sign,
    Zero,
};

// The largest UNPACK: 256 vectors (NUM 0).
constexpr u32 kMaxUnpackVectors = 256;

// `count` vectors (1-256) to `address` (qwords of VU1 data memory).
constexpr u32 unpack(UnpackFormat format, u32 count, u32 address, UnpackAddress mode = UnpackAddress::Absolute,
                     UnpackExtend extend = UnpackExtend::Sign)
{
    EMBER_ASSERT(count >= 1 && count <= kMaxUnpackVectors && address < 1024);
    const u32 immediate =
        address | (extend == UnpackExtend::Zero ? 1u << 14 : 0u) | (mode == UnpackAddress::AddTops ? 1u << 15 : 0u);
    return (immediate & 0xFFFFu) | ((count & 0xFFu) << 16) |
           ((static_cast<u32>(Cmd::Unpack) | static_cast<u32>(format)) << 24);
}

// The qwords an UNPACK's data takes in the packet: whole words, padded to a qword.
constexpr u32 unpack_qwords(UnpackFormat format, u32 count)
{
    const u32 vn = (static_cast<u32>(format) >> 2) & 3u; // components less one
    const u32 vl = static_cast<u32>(format) & 3u;        // 32, 16, 8 bits, or 5551
    const u32 bits = vl == 3u ? 16u : (32u >> vl) * (vn + 1u);
    const u32 words = (bits * count + 31u) / 32u;
    return (words + 3u) / 4u;
}

} // namespace ember::gfx::vif
