// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: time_tests.cpp
// Brief: time::now() and time::cycles(): both advance, now() is monotonic, the two agree on how
//        long 20 ms is (on the PS2: T2 against COP0 Count), and the conversions are exact on
//        whole units, past 2^32 ticks and past ps2sdk's 30-second overflow.
// ================================================================================================

#include "ember/engine/time/time.hpp"

#include "ember/engine/test/test.hpp"

using namespace ember;

namespace
{

// Spins until now() has moved `ticks` on and reports what both clocks saw. The iteration bound
// turns a stopped clock into a failure instead of a hang.
bool spin(u64 ticks, u64* elapsed_ticks, u32* elapsed_cycles)
{
    const u64 start = time::now();
    const u32 start_cycles = time::cycles();

    for (u32 i = 0; i < 20'000'000; ++i)
    {
        const u64 now = time::now();
        if (now - start >= ticks)
        {
            *elapsed_cycles = time::cycles() - start_cycles;
            *elapsed_ticks = now - start;
            return true;
        }
    }

    return false;
}

} // namespace

EMBER_TEST(Time, ClocksAdvance)
{
    u64 ticks = 0;
    u32 cycles = 0;

    // A stopped now() would mean ps2sdk's timer never started.
    EMBER_REQUIRE(spin(time::ms_to_ticks(2), &ticks, &cycles));
    EMBER_CHECK(ticks >= time::ms_to_ticks(2));
    EMBER_CHECK(cycles > 0);
}

EMBER_TEST(Time, NowIsMonotonic)
{
    u64 previous = time::now();
    u32 backwards = 0;

    for (u32 i = 0; i < 10000; ++i)
    {
        const u64 now = time::now();
        backwards += now < previous ? 1u : 0u;
        previous = now;
    }

    EMBER_CHECK_EQ(backwards, 0u);
}

EMBER_TEST(Time, ClockRatesAgree)
{
    u64 ticks = 0;
    u32 cycles = 0;
    EMBER_REQUIRE(spin(time::ms_to_ticks(20), &ticks, &cycles));

    // On the PS2 these are two different counters (T2 and COP0 Count): a wrong kCyclesPerSecond
    // or kTicksPerSecond shows here.
    const f32 tick_ms = time::ticks_to_ms(ticks);
    const f32 cycle_ms = time::cycles_to_ms(cycles);
    EMBER_CHECK_NEAR(cycle_ms, tick_ms, tick_ms * 0.02f);
}

EMBER_TEST(Time, Conversions)
{
    // Whole units are exact (the values below are exact in f32 on both platforms).
    EMBER_CHECK_EQ(time::ticks_to_seconds(time::kTicksPerSecond), 1.0f);
    EMBER_CHECK_EQ(time::ticks_to_ms(time::kTicksPerSecond), 1000.0f);
    EMBER_CHECK_EQ(time::ticks_to_ms(time::kTicksPerSecond / 1000), 1.0f);
    EMBER_CHECK_EQ(time::cycles_to_us(time::kCyclesPerSecond / 1000), 1000.0f);
    EMBER_CHECK_EQ(time::cycles_to_ms(time::kCyclesPerSecond / 1000 * 16), 16.0f);

    // Past 2^32 ticks the high half counts.
    EMBER_CHECK_EQ(time::ticks_to_seconds(time::kTicksPerSecond * 64), 64.0f);

    EMBER_CHECK_EQ(time::ms_to_ticks(0), 0ull);
    EMBER_CHECK_EQ(time::ms_to_ticks(1500), time::kTicksPerSecond * 3 / 2);

    // ps2sdk's TimerUSec2BusClock wraps at 30 s; ms_to_ticks is exact for any u32.
    EMBER_CHECK_EQ(time::ms_to_ticks(90000), time::kTicksPerSecond * 90);
    EMBER_CHECK_EQ(time::ms_to_ticks(0xFFFFFFFFu), 0xFFFFFFFFull * (time::kTicksPerSecond / 1000));
}
