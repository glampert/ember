// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: callstack_tests.cpp
// Brief: The call stack collector (engine/debug/callstack.hpp) on real EE code, where it is built
//        (EMBER_ENABLE_CALLSTACK, PS2): a capture three calls deep names each caller, innermost
//        first. The stubs elsewhere capture nothing. The unwinder's cases are mips_unwind_tests.cpp.
// ================================================================================================

#include "ember/engine/debug/callstack.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;

#if EMBER_ENABLE_CALLSTACK

namespace
{

// A capture in level_3 reports the calls in level_2, level_1 and the test. noipa keeps GCC from
// inlining, cloning or tail-calling them; the + 1 after each call keeps it a real call.
EMBER_NOIPA u32 level_3(std::span<usize> frames)
{
    return debug::capture_callstack(frames);
}

EMBER_NOIPA u32 level_2(std::span<usize> frames)
{
    return level_3(frames) + 1;
}

EMBER_NOIPA u32 level_1(std::span<usize> frames)
{
    return level_2(frames) + 1;
}

// Whether address lies in the function that starts at begin: the functions are a few dozen
// instructions, so a call site sits well within 256 bytes of the start.
bool inside(usize address, u32 (*function)(std::span<usize>))
{
    const usize begin = reinterpret_cast<usize>(function);
    return address > begin && address < begin + 256u;
}

} // namespace

EMBER_TEST(Callstack, NamesEachCaller)
{
    usize frames[debug::kMaxCallstackFrames] = {};
    const u32 count = level_1(frames) - 2;

    // The test body, the runner and main lie above: at least 4 frames.
    EMBER_REQUIRE(count >= 4);
    EMBER_CHECK(inside(frames[0], level_2));
    EMBER_CHECK(inside(frames[1], level_1));

    // Each frame is a jal: opcode 3.
    for (u32 i = 0; i < 3; ++i)
    {
        const u32 instruction = *reinterpret_cast<const u32*>(frames[i]);
        EMBER_CHECK_EQ(instruction >> 26, 3u);
    }
}

EMBER_TEST(Callstack, StopsWhenFull)
{
    usize frames[2] = {};
    EMBER_CHECK_EQ(level_1(frames) - 2, 2u);
    EMBER_CHECK(inside(frames[0], level_2));
    EMBER_CHECK(inside(frames[1], level_1));
}

#else // EMBER_ENABLE_CALLSTACK

EMBER_TEST(Callstack, StubCapturesNothing)
{
    usize frames[4] = {};
    EMBER_CHECK_EQ(debug::capture_callstack(frames), 0u);
}

#endif // EMBER_ENABLE_CALLSTACK
