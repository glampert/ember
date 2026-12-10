// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: mips_unwind.cpp
// Brief: EE call stack unwinding by MIPS prologue scanning (mips_unwind.hpp).
//
// Derived from quake2-ps2: src/ps2/debug/stack_trace.cpp. Its notes, kept:
//   - Unwinding the EE comes down to two numbers per frame: how many bytes the function took off
//     $sp, and where in that frame it spilled $ra. Nothing records them at run time (no frame
//     pointer, no unwind tables under -fno-exceptions), so both are read back out of the code.
//   - The scan goes BACKWARD from the pc to the function's prologue, then forward through it.
//     ps2sdk's unwinder (libdebug's ps2GetStackTrace) scans forward for the epilogue instead, which
//     breaks on exactly the paths worth tracing: GCC sinks cold blocks past the return, so from a
//     fatal branch the scan ran off the end of the function and read the next one's prologue
//     (`addiu $sp, $sp, -2096` read unsigned: a +63,440 byte frame). From anywhere in a function,
//     cold blocks included, the first NEGATIVE `addiu $sp, $sp, imm` that owns a $ra spill is its
//     prologue; a positive one on the way back is its epilogue, hence the sign in the match.
//   - Checked against the DWARF frame information of a debug build at 11,129 call sites: it agreed
//     at 11,099 and gave up cleanly at the other 30 (frames opened from a register). A wrong
//     address in a crash report costs more than a missing one.
// ================================================================================================

#include "ember/engine/debug/mips_unwind.hpp"

namespace ember::debug
{
namespace
{

// I-type instructions matched on opcode and both register fields; the low half is the immediate.
constexpr u32 kITypeMask = 0xFFFF0000u;
constexpr u32 kAddiuSpSp = 0x27BD0000u; // addiu $sp, $sp, imm
constexpr u32 kSdRaSp = 0xFFBF0000u;    // sd    $ra, imm($sp)
constexpr u32 kSwRaSp = 0xAFBF0000u;    // sw    $ra, imm($sp)

// R-type "<op> $sp, $sp, <reg>": opcode, rs and rd fixed, rt and the function code free.
constexpr u32 kSpRegOpMask = 0xFFE0FFC0u;
constexpr u32 kSpRegOp = 0x03A0E800u;

// How far back a prologue may be (the largest functions are a few thousand instructions): a shape
// the scan cannot decode ends the walk instead of scanning to the bottom of the code.
constexpr u32 kMaxPrologueScan = 8192;

// How far past its first instruction a prologue may run: GCC spills $ra within the first few.
constexpr u32 kMaxPrologueBodyScan = 64;

// A jal leaves $ra past its delay slot: 8 bytes back is the call itself.
constexpr u32 kCallToReturn = 8;

s32 immediate_of(u32 instruction)
{
    return static_cast<s16>(static_cast<u16>(instruction & 0xFFFFu));
}

// Anything that can end the straight run of instructions read as a prologue.
bool is_branch_or_jump(u32 instruction)
{
    const u32 opcode = instruction >> 26;
    switch (opcode)
    {
    case 0x00u: // SPECIAL: only jr and jalr
    {
        const u32 funct = instruction & 0x3Fu;
        return funct == 0x08u || funct == 0x09u;
    }
    case 0x01u: // REGIMM: bltz, bgez, bltzal, bgezal
    case 0x02u: // j
    case 0x03u: // jal
    case 0x04u: // beq
    case 0x05u: // bne
    case 0x06u: // blez
    case 0x07u: // bgtz
    case 0x14u: // beql
    case 0x15u: // bnel
    case 0x16u: // blezl
    case 0x17u: // bgtzl
        return true;
    default: return false;
    }
}

// addu/subu/daddu/dsubu $sp, $sp, <reg>: how GCC opens a frame too large for addiu steps, with the
// size loaded into a register first. Recovering it means tracking the register back through its
// lui/ori, which is where this unwinder stops and says so.
bool is_register_sp_adjust(u32 instruction)
{
    if ((instruction & kSpRegOpMask) != kSpRegOp)
    {
        return false;
    }

    const u32 funct = instruction & 0x3Fu;
    return funct == 0x21u || funct == 0x23u || funct == 0x2Du || funct == 0x2Fu;
}

struct FrameLayout
{
    s32 frame_size = 0; // bytes the prologue took off $sp
    s32 ra_offset = 0;  // where $ra was spilled, from the function's $sp
    u32 prologue = 0;   // the address of the prologue's first instruction
};

enum class PrologueScan : u8
{
    NotAPrologue, // some other adjustment: keep looking further back
    Undecodable,  // a real prologue that cannot be measured: stop
    Decoded,
};

// Reads the straight-line prologue starting at code[first] and works out the frame it opens. Also
// the test of whether it is one: a function stores $ra within a few instructions of opening its
// frame, at an offset inside it.
PrologueScan scan_prologue(std::span<const u32> code, usize first, FrameLayout& out)
{
    s32 frame_size = -immediate_of(code[first]);
    if (frame_size <= 0)
    {
        return PrologueScan::NotAPrologue;
    }

    s32 ra_offset = -1;
    for (usize i = 1; i < kMaxPrologueBodyScan; ++i)
    {
        const usize at = first + i;
        if (at >= code.size())
        {
            break;
        }

        // A branch ends the prologue, but its delay slot runs either way and GCC often fills it with
        // prologue work, the $ra spill included: read the slot, then stop.
        const bool ends_prologue = is_branch_or_jump(code[at]);
        const usize slot = ends_prologue ? at + 1 : at;
        if (slot >= code.size())
        {
            break;
        }

        const u32 instruction = code[slot];
        if (is_register_sp_adjust(instruction))
        {
            return PrologueScan::Undecodable;
        }

        const u32 masked = instruction & kITypeMask;
        if (masked == kAddiuSpSp)
        {
            // addiu's immediate stops at 32767, so a larger frame opens in several steps. Each one
            // moves $sp further down, so a spill made before it sits that much higher above $sp.
            const s32 more = -immediate_of(instruction);
            if (more <= 0)
            {
                break; // positive: an epilogue, the prologue ended before it
            }

            frame_size += more;
            if (ra_offset >= 0)
            {
                ra_offset += more;
            }
        }
        else if ((masked == kSdRaSp || masked == kSwRaSp) && ra_offset < 0)
        {
            ra_offset = immediate_of(instruction);
        }

        if (ends_prologue)
        {
            break;
        }
    }

    if (ra_offset < 0 || ra_offset >= frame_size)
    {
        return PrologueScan::NotAPrologue;
    }

    out.frame_size = frame_size;
    out.ra_offset = ra_offset;
    return PrologueScan::Decoded;
}

// The frame layout of the function that contains pc; false when it cannot tell.
bool decode_frame(const MemoryImage& code, u32 pc, FrameLayout& out)
{
    if (!code.contains(pc) || (pc & 3u) != 0)
    {
        return false;
    }

    const usize pc_index = (pc - code.base) / 4u;
    for (usize back = 0; back < kMaxPrologueScan && back <= pc_index; ++back)
    {
        const usize at = pc_index - back;
        if ((code.words[at] & kITypeMask) != kAddiuSpSp)
        {
            continue;
        }

        // Not every adjustment opens a frame: later steps of a multi-step one look the same alone,
        // and a positive one is an epilogue crossed on the way back (the pc in a cold block sunk
        // past the return). A rejected candidate keeps the scan going.
        switch (scan_prologue(code.words, at, out))
        {
        case PrologueScan::Decoded: out.prologue = code.base + static_cast<u32>(at) * 4u; return true;
        case PrologueScan::Undecodable: return false;
        case PrologueScan::NotAPrologue: break;
        }
    }

    // Nothing decodable within reach. A frame that never spills $ra makes no calls, so nothing
    // above it would be worth reporting anyway.
    return false;
}

// jal's target: the low 28 bits from the instruction, the high 4 from the delay slot's address.
bool jal_target(u32 instruction, u32 address, u32& target)
{
    if ((instruction >> 26) != 0x03u)
    {
        return false;
    }

    target = ((address + 4u) & 0xF0000000u) | ((instruction & 0x03FFFFFFu) << 2);
    return true;
}

bool is_jalr(u32 instruction)
{
    return (instruction >> 26) == 0x00u && (instruction & 0x3Fu) == 0x09u;
}

} // namespace

bool MemoryImage::contains(u32 address) const
{
    return address >= base && (address - base) / 4u < words.size();
}

bool MemoryImage::read(u32 address, u32& out) const
{
    if ((address & 3u) != 0 || !contains(address))
    {
        return false;
    }

    out = words[(address - base) / 4u];
    return true;
}

u32 walk_stack(const MemoryImage& code, const MemoryImage& stack, u32 pc, u32 sp, std::span<u32> frames)
{
    u32 count = 0;
    u32 frame_pc = pc;
    while (count < frames.size())
    {
        FrameLayout layout;
        if (!decode_frame(code, frame_pc, layout))
        {
            break;
        }

        // $sp is 16-aligned and the spill offset a multiple of 4; read() checks both anyway, since
        // on a crash $sp may be anything.
        u32 return_address = 0;
        if (!stack.read(sp + static_cast<u32>(layout.ra_offset), return_address))
        {
            break;
        }

        // Off the top of the call chain: crt0 enters main with $ra spilled as 0. A return outside
        // our code (into the kernel's thread start, or a slot holding something else) cannot be
        // decoded further and may not be a return address at all: it ends the walk unreported.
        if (return_address < kCallToReturn || !code.contains(return_address - kCallToReturn))
        {
            break;
        }

        // The caller's frame is decoded from the call, not the return address: a call that ends a
        // noreturn function (report_stall's into fatal_error) returns to the first instruction of
        // the next function, whose prologue the scan would read instead.
        sp += static_cast<u32>(layout.frame_size);
        frame_pc = return_address - kCallToReturn;
        frames[count] = return_address - kCallToReturn;
        ++count;
    }

    return count;
}

u32 walk_fault(const MemoryImage& code, const MemoryImage& stack, u32 pc, u32 sp, u32 ra, std::span<u32> frames)
{
    FrameLayout layout;
    const bool decoded = decode_frame(code, pc, layout);

    // The call that $ra returns from. A jal names the callee's first instruction: if that lies at
    // or before pc, and after the prologue the scan found (or the scan found none), the callee is
    // the faulting function and the prologue belonged to a function before it. A function that
    // made a call since its prologue holds a $ra inside itself, whose call targets another
    // function: outside (prologue, pc], so it is never taken for frameless. Through jalr the
    // callee is unknown, so $ra is trusted only when the scan found nothing.
    bool frameless = false;
    u32 call = 0;
    if (ra >= kCallToReturn && code.read(ra - kCallToReturn, call))
    {
        u32 callee = 0;
        if (jal_target(call, ra - kCallToReturn, callee))
        {
            frameless = callee <= pc && (!decoded || layout.prologue < callee);
        }
        else if (is_jalr(call))
        {
            frameless = !decoded;
        }
    }

    if (!frameless)
    {
        return walk_stack(code, stack, pc, sp, frames);
    }

    if (frames.empty())
    {
        return 0;
    }

    // $sp has not moved: the caller's frame is the one $sp points at.
    frames[0] = ra - kCallToReturn;
    return 1 + walk_stack(code, stack, ra - kCallToReturn, sp, frames.subspan(1));
}

} // namespace ember::debug
