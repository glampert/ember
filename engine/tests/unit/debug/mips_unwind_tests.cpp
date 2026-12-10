// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: mips_unwind_tests.cpp
// Brief: The EE unwinder (engine/debug/mips_unwind.hpp) on hand-assembled code and stack images, on
//        both platforms: plain frames, frames opened in two steps, the $ra spill in a delay slot, a
//        cold block past the epilogue, register-sized frames, the top of the stack, and every way
//        the walk must stop instead of guessing. The real capture runs in callstack_tests.cpp (PS2).
// ================================================================================================

#include "ember/engine/debug/mips_unwind.hpp"
#include "ember/engine/test/test.hpp"

#include <array>

using namespace ember;
using namespace ember::debug;

namespace
{

constexpr u32 kCodeBase = 0x00100000u;
constexpr u32 kStackBase = 0x01F00000u;

// The few instructions the tests need.
constexpr u32 addiu_sp(s32 imm)
{
    return 0x27BD0000u | static_cast<u16>(imm);
}
constexpr u32 sd_ra(s32 offset)
{
    return 0xFFBF0000u | static_cast<u16>(offset);
}
constexpr u32 sw_ra(s32 offset)
{
    return 0xAFBF0000u | static_cast<u16>(offset);
}
constexpr u32 ld_ra(s32 offset)
{
    return 0xDFBF0000u | static_cast<u16>(offset);
}
constexpr u32 jal(u32 target)
{
    return 0x0C000000u | ((target >> 2) & 0x03FFFFFFu);
}
constexpr u32 beq_zero_zero(s32 offset)
{
    return 0x10000000u | static_cast<u16>(offset);
}
constexpr u32 kJrRa = 0x03E00008u;
constexpr u32 kNop = 0x00000000u;
constexpr u32 kDsubuSpSpV0 = 0x03A2E82Fu; // dsubu $sp, $sp, $v0

// A code image assembled one instruction at a time.
struct Code
{
    std::array<u32, 256> words{};
    u32 size = 0;

    u32 emit(u32 instruction)
    {
        const u32 address = kCodeBase + size * 4u;
        words[size] = instruction;
        ++size;
        return address;
    }

    u32 next() const { return kCodeBase + size * 4u; }

    // The whole array: the instructions emitted, then nops, so a caller's return address made up
    // past the last one still lies in the code.
    MemoryImage image() const { return MemoryImage{ kCodeBase, std::span<const u32>{ words.data(), words.size() } }; }
};

constexpr u32 kCodeEnd = kCodeBase + 256u * 4u;

// A stack image large enough for a frame opened in two steps (32 KB).
struct Stack
{
    std::array<u32, 9000> words{};

    void store(u32 address, u32 value) { words[(address - kStackBase) / 4u] = value; }

    MemoryImage image() const { return MemoryImage{ kStackBase, std::span<const u32>{ words.data(), words.size() } }; }
};

// outer (32-byte frame, $ra at 16) calls mid (48, $ra at 40), which calls inner (16, $ra at 8).
struct Chain
{
    Code code;
    Stack stack;
    u32 outer_call = 0;
    u32 mid_call = 0;
    u32 inner_pc = 0;
    u32 inner_sp = kStackBase + 0x100u;
};

void build_chain(Chain& chain)
{
    Code& code = chain.code;

    // outer
    code.emit(addiu_sp(-32));
    code.emit(sd_ra(16));
    chain.outer_call = code.emit(jal(0)); // the target does not matter to the unwinder
    code.emit(kNop);
    const u32 outer_return = code.emit(ld_ra(16));
    code.emit(kJrRa);
    code.emit(addiu_sp(32));

    // mid
    code.emit(addiu_sp(-48));
    code.emit(sd_ra(40));
    chain.mid_call = code.emit(jal(0));
    code.emit(kNop);
    const u32 mid_return = code.emit(ld_ra(40));
    code.emit(kJrRa);
    code.emit(addiu_sp(48));

    // inner, stopped in its body
    code.emit(addiu_sp(-16));
    code.emit(sd_ra(8));
    chain.inner_pc = code.emit(kNop);
    code.emit(ld_ra(8));
    code.emit(kJrRa);
    code.emit(addiu_sp(16));

    const u32 mid_sp = chain.inner_sp + 16u;
    const u32 outer_sp = mid_sp + 48u;
    chain.stack.store(chain.inner_sp + 8u, mid_return);
    chain.stack.store(mid_sp + 40u, outer_return);
    chain.stack.store(outer_sp + 16u, 0); // crt0 enters main with $ra spilled as 0
}

} // namespace

EMBER_TEST(MipsUnwind, WalksToTheTopOfTheStack)
{
    Chain chain;
    build_chain(chain);

    std::array<u32, 8> frames{};
    const u32 count = walk_stack(chain.code.image(), chain.stack.image(), chain.inner_pc, chain.inner_sp, frames);

    // Each frame is the jal, not the return address past its delay slot.
    EMBER_REQUIRE(count == 2);
    EMBER_CHECK_EQ(frames[0], chain.mid_call);
    EMBER_CHECK_EQ(frames[1], chain.outer_call);
}

EMBER_TEST(MipsUnwind, StopsWhenFramesAreFull)
{
    Chain chain;
    build_chain(chain);

    std::array<u32, 1> frames{};
    EMBER_CHECK_EQ(walk_stack(chain.code.image(), chain.stack.image(), chain.inner_pc, chain.inner_sp, frames), 1u);
    EMBER_CHECK_EQ(frames[0], chain.mid_call);

    EMBER_CHECK_EQ(walk_stack(chain.code.image(), chain.stack.image(), chain.inner_pc, chain.inner_sp, {}), 0u);
}

EMBER_TEST(MipsUnwind, StopsOutsideTheImages)
{
    Chain chain;
    build_chain(chain);
    std::array<u32, 8> frames{};

    // A pc outside the code, or misaligned.
    EMBER_CHECK_EQ(walk_stack(chain.code.image(), chain.stack.image(), kCodeBase - 4u, chain.inner_sp, frames), 0u);
    EMBER_CHECK_EQ(walk_stack(chain.code.image(), chain.stack.image(), kCodeEnd, chain.inner_sp, frames), 0u);
    EMBER_CHECK_EQ(walk_stack(chain.code.image(), chain.stack.image(), chain.inner_pc + 2u, chain.inner_sp, frames),
                   0u);

    // A $sp that puts the $ra slot outside the stack (a smashed stack): the walk ends, nothing is read.
    EMBER_CHECK_EQ(walk_stack(chain.code.image(), chain.stack.image(), chain.inner_pc, 0u, frames), 0u);
    EMBER_CHECK_EQ(walk_stack(chain.code.image(), chain.stack.image(), chain.inner_pc, 0xFFFFFFF0u, frames), 0u);
    EMBER_CHECK_EQ(walk_stack(chain.code.image(), chain.stack.image(), chain.inner_pc, chain.inner_sp + 2u, frames),
                   0u);
}

EMBER_TEST(MipsUnwind, FrameOpenedInTwoSteps)
{
    // addiu's immediate stops at 32767: a 32 KB frame opens in two steps, and the spill made
    // between them sits 112 bytes further from the final $sp.
    Code code;
    code.emit(addiu_sp(-32000));
    code.emit(sd_ra(31992));
    code.emit(addiu_sp(-112));
    const u32 pc = code.emit(kNop);

    Stack stack;
    const u32 sp = kStackBase;
    const u32 caller_return = kCodeBase + 0x40u;
    stack.store(sp + 31992u + 112u, caller_return);

    std::array<u32, 4> frames{};
    const u32 count = walk_stack(code.image(), stack.image(), pc, sp, std::span<u32>{ frames.data(), 1 });
    EMBER_REQUIRE(count == 1);
    EMBER_CHECK_EQ(frames[0], caller_return - 8u);
}

EMBER_TEST(MipsUnwind, SpillInABranchDelaySlot)
{
    Code code;
    code.emit(addiu_sp(-32));
    code.emit(beq_zero_zero(4));
    code.emit(sw_ra(24)); // the delay slot runs either way
    const u32 pc = code.emit(kNop);

    Stack stack;
    const u32 sp = kStackBase + 0x80u;
    stack.store(sp + 24u, kCodeBase + 0x200u);

    std::array<u32, 1> frames{};
    EMBER_REQUIRE(walk_stack(code.image(), stack.image(), pc, sp, frames) == 1);
    EMBER_CHECK_EQ(frames[0], kCodeBase + 0x200u - 8u);
}

EMBER_TEST(MipsUnwind, ColdBlockPastTheEpilogue)
{
    // GCC sinks a fatal branch past the return: the scan back crosses the positive addiu of the
    // epilogue and must not read it as a frame.
    Code code;
    code.emit(addiu_sp(-32));
    code.emit(sd_ra(16));
    code.emit(kNop);
    code.emit(ld_ra(16));
    code.emit(kJrRa);
    code.emit(addiu_sp(32));
    const u32 pc = code.emit(jal(0)); // the cold block
    code.emit(kNop);

    Stack stack;
    const u32 sp = kStackBase + 0x40u;
    stack.store(sp + 16u, kCodeBase + 0x300u);

    std::array<u32, 1> frames{};
    EMBER_REQUIRE(walk_stack(code.image(), stack.image(), pc, sp, frames) == 1);
    EMBER_CHECK_EQ(frames[0], kCodeBase + 0x300u - 8u);
}

EMBER_TEST(MipsUnwind, RegisterSizedFrameIsUndecodable)
{
    Code code;
    code.emit(addiu_sp(-16));
    code.emit(sd_ra(8));
    code.emit(kDsubuSpSpV0); // the rest of the frame, sized in a register
    const u32 pc = code.emit(kNop);

    Stack stack;
    const u32 sp = kStackBase + 0x40u;
    stack.store(sp + 8u, kCodeBase + 0x300u);

    std::array<u32, 1> frames{};
    EMBER_CHECK_EQ(walk_stack(code.image(), stack.image(), pc, sp, frames), 0u);
}

EMBER_TEST(MipsUnwind, NoSpillIsNoFrame)
{
    // A frame that never spills $ra (a leaf), with nothing before it: no prologue to stand behind.
    Code code;
    code.emit(addiu_sp(-16));
    code.emit(kNop);
    const u32 pc = code.emit(kNop);

    Stack stack;
    std::array<u32, 1> frames{};
    EMBER_CHECK_EQ(walk_stack(code.image(), stack.image(), pc, kStackBase, frames), 0u);
}

EMBER_TEST(MipsUnwind, StopsAtAReturnOutsideTheCode)
{
    // The kernel's thread start, or a slot holding something else: not reported.
    Chain chain;
    build_chain(chain);
    chain.stack.store(chain.inner_sp + 16u + 40u, 0x43B3FFF8u); // mid's slot: outer's return

    std::array<u32, 8> frames{};
    EMBER_CHECK_EQ(walk_stack(chain.code.image(), chain.stack.image(), chain.inner_pc, chain.inner_sp, frames), 1u);
    EMBER_CHECK_EQ(frames[0], chain.mid_call);

    chain.stack.store(chain.inner_sp + 16u + 40u, kCodeEnd + 8u); // just past the code
    EMBER_CHECK_EQ(walk_stack(chain.code.image(), chain.stack.image(), chain.inner_pc, chain.inner_sp, frames), 1u);
}

EMBER_TEST(MipsUnwind, CallerEndingInANoreturnCall)
{
    // stalled (16-byte frame, $ra at 8) ends with a call that never returns, so its return address
    // is the first instruction of next, whose prologue (64 bytes, $ra at 56) must not be read for
    // stalled's frame. outer (32 bytes, $ra at 16) called stalled.
    Code code;
    code.emit(addiu_sp(-32));
    code.emit(sd_ra(16));
    const u32 outer_call = code.emit(jal(0));
    code.emit(kNop);
    const u32 outer_return = code.emit(ld_ra(16));
    code.emit(kJrRa);
    code.emit(addiu_sp(32));

    code.emit(addiu_sp(-16));
    code.emit(sd_ra(8));
    const u32 noreturn_call = code.emit(jal(0));
    code.emit(kNop);

    code.emit(addiu_sp(-64)); // next, right after the delay slot
    code.emit(sd_ra(56));
    const u32 callee_pc = code.emit(kNop);

    // The callee's frame (64 bytes, $ra at 56: next's layout, reused) holds stalled's return.
    Stack stack;
    const u32 callee_sp = kStackBase + 0x100u;
    const u32 stalled_sp = callee_sp + 64u;
    const u32 outer_sp = stalled_sp + 16u;
    stack.store(callee_sp + 56u, noreturn_call + 8u);
    stack.store(stalled_sp + 8u, outer_return);
    stack.store(outer_sp + 16u, 0);

    std::array<u32, 4> frames{};
    EMBER_REQUIRE(walk_stack(code.image(), stack.image(), callee_pc, callee_sp, frames) == 2);
    EMBER_CHECK_EQ(frames[0], noreturn_call);
    EMBER_CHECK_EQ(frames[1], outer_call);
}

EMBER_TEST(MipsUnwind, FaultInAFramelessFunction)
{
    // previous (a framed function), then leaf (no frame), then caller (32-byte frame, $ra at 16)
    // which calls leaf. A fault in leaf: the backward scan finds previous's prologue, which $ra's
    // call (jal leaf) shows to lie before the faulting function.
    Code code;
    code.emit(addiu_sp(-16));
    code.emit(sd_ra(8));
    code.emit(kNop);
    code.emit(ld_ra(8));
    code.emit(kJrRa);
    code.emit(addiu_sp(16));

    const u32 leaf = code.emit(kNop);
    const u32 fault_pc = code.emit(kNop);
    code.emit(kJrRa);
    code.emit(kNop);

    code.emit(addiu_sp(-32));
    code.emit(sd_ra(16));
    const u32 call = code.emit(jal(leaf));
    code.emit(kNop);
    const u32 caller_return = code.emit(ld_ra(16));
    code.emit(kJrRa);
    code.emit(addiu_sp(32));

    Stack stack;
    const u32 sp = kStackBase + 0x200u; // the caller's: leaf never moved it
    stack.store(sp + 16u, 0);           // the caller is the top of the chain

    std::array<u32, 4> frames{};
    EMBER_REQUIRE(walk_fault(code.image(), stack.image(), fault_pc, sp, caller_return, frames) == 1);
    EMBER_CHECK_EQ(frames[0], call);

    // Without $ra the walk can only go by previous's prologue, which reads previous's slot: the
    // wrong frame. walk_fault exists for this.
    stack.store(sp + 8u, kCodeBase + 0x100u);
    EMBER_CHECK_EQ(walk_stack(code.image(), stack.image(), fault_pc, sp, frames), 1u);
    EMBER_CHECK(frames[0] != call);

    // A smashed $sp: the first frame still comes from $ra, then the walk stops.
    EMBER_CHECK_EQ(walk_fault(code.image(), stack.image(), fault_pc, 0u, caller_return, frames), 1u);
    EMBER_CHECK_EQ(frames[0], call);
}

EMBER_TEST(MipsUnwind, FaultInAFramedFunctionIgnoresRa)
{
    // framed (32-byte frame, $ra at 16) calls callee, which returned, then faults. The live $ra
    // returns into framed itself (jal callee, after pc): the walk goes by framed's own frame.
    Code code;
    code.emit(addiu_sp(-32));
    code.emit(sd_ra(16));
    const u32 callee_call = code.emit(jal(kCodeBase + 0x80u));
    code.emit(kNop);
    const u32 live_ra = code.next();
    const u32 fault_pc = code.emit(kNop);
    code.emit(ld_ra(16));
    code.emit(kJrRa);
    code.emit(addiu_sp(32));

    Stack stack;
    const u32 sp = kStackBase + 0x40u;
    const u32 outer_return = kCodeBase + 0x3F0u;
    stack.store(sp + 16u, outer_return);

    std::array<u32, 4> frames{};
    EMBER_REQUIRE(walk_fault(code.image(), stack.image(), fault_pc, sp, live_ra, frames) >= 1);
    EMBER_CHECK_EQ(frames[0], outer_return - 8u);
    EMBER_CHECK(frames[0] != callee_call);
}

EMBER_TEST(MipsUnwind, MemoryImageReads)
{
    const std::array<u32, 2> words{ 0x11111111u, 0x22222222u };
    const MemoryImage image{ 0x1000u, std::span<const u32>{ words.data(), words.size() } };

    u32 value = 0;
    EMBER_CHECK(image.read(0x1004u, value));
    EMBER_CHECK_EQ(value, 0x22222222u);
    EMBER_CHECK(!image.read(0x1008u, value));
    EMBER_CHECK(!image.read(0x0FFCu, value));
    EMBER_CHECK(!image.read(0x1002u, value));
    EMBER_CHECK(image.contains(0x1000u));
    EMBER_CHECK(!image.contains(0x1008u));
}
