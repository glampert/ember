// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: interrupt_tests.cpp
// Brief: PS2 only: InterruptHandler on VBLANK start (counting, two handlers on one line,
//        uninstall) and T2 Alarm (one-shot, periodic, stop before firing). Empty on PC.
//
// Callbacks run in interrupt context: they only count and read time::cycles() (one mfc0;
// time::now() disables interrupts and is not for handlers).
// ================================================================================================

#include "ember/engine/test/test.hpp"

#if EMBER_PLATFORM_PS2

    #include "ember/engine/ps2/sys/interrupt.hpp"
    #include "ember/engine/sys/thread.hpp"
    #include "ember/engine/time/time.hpp"

using namespace ember;

namespace
{

struct Count
{
    volatile u32 value = 0;
    volatile u32 cycles = 0; // time::cycles() at the last call
};

void count(Count& counter)
{
    counter.value = counter.value + 1;
    counter.cycles = time::cycles();
}

} // namespace

EMBER_TEST(Interrupt, VblankHandlerCounts)
{
    Count vblanks;
    sys::ps2::InterruptHandler handler;
    EMBER_REQUIRE(handler.install(sys::ps2::Intc::VblankStart, &count, vblanks));
    EMBER_CHECK(handler.installed());

    sys::sleep_us(100'000);
    const u32 counted = vblanks.value;
    EMBER_CHECK(counted >= 4 && counted <= 7); // 6 at 59.94 Hz, 5 at 50 Hz

    handler.uninstall();
    EMBER_CHECK(!handler.installed());
    sys::sleep_us(50'000);
    EMBER_CHECK_EQ(vblanks.value, counted);
}

// The handler's return value lets the line's later handlers run.
EMBER_TEST(Interrupt, TwoHandlersOnOneLine)
{
    Count first;
    Count second;
    sys::ps2::InterruptHandler a;
    sys::ps2::InterruptHandler b;
    EMBER_REQUIRE(a.install(sys::ps2::Intc::VblankStart, &count, first));
    EMBER_REQUIRE(b.install(sys::ps2::Intc::VblankStart, &count, second));

    sys::sleep_us(100'000);
    a.uninstall();
    b.uninstall();

    EMBER_CHECK(first.value >= 4);
    EMBER_CHECK(second.value >= 4);
    EMBER_CHECK(first.value - second.value + 1 <= 2); // the same interrupts, give or take one
}

EMBER_TEST(Alarm, OneShot)
{
    Count fired;
    sys::ps2::Alarm alarm;
    const u32 start = time::cycles();
    EMBER_REQUIRE(alarm.start(time::ms_to_ticks(10), &count, fired, false));
    EMBER_CHECK(alarm.active());

    sys::sleep_us(40'000);
    EMBER_CHECK_EQ(fired.value, 1u);
    EMBER_CHECK(!alarm.active());
    EMBER_CHECK(time::cycles_to_ms(fired.cycles - start) >= 9.9f);

    alarm.stop(); // after firing: nothing to release
}

EMBER_TEST(Alarm, Periodic)
{
    Count fired;
    sys::ps2::Alarm alarm;
    EMBER_REQUIRE(alarm.start(time::ms_to_ticks(5), &count, fired, true));

    sys::sleep_us(52'000);
    const u32 counted = fired.value;
    EMBER_CHECK(alarm.active());
    alarm.stop();
    EMBER_CHECK(!alarm.active());
    EMBER_CHECK(counted >= 9 && counted <= 11); // every 5 ms over 52 ms

    const u32 after_stop = fired.value;
    sys::sleep_us(20'000);
    EMBER_CHECK_EQ(fired.value, after_stop);
}

EMBER_TEST(Alarm, StopBeforeFiring)
{
    Count fired;
    {
        sys::ps2::Alarm alarm;
        EMBER_REQUIRE(alarm.start(time::ms_to_ticks(30), &count, fired, false));
    } // the destructor stops it
    sys::sleep_us(60'000);
    EMBER_CHECK_EQ(fired.value, 0u);
}

#endif // EMBER_PLATFORM_PS2
