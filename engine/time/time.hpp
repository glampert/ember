// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: time.hpp
// Brief: The engine's clocks: time::now(), 64 bits for any span, and time::cycles(), a cheap 32-bit
//        counter for short spans (profiler markers, waits). docs/architecture/core.md §7, D-42.
//
//   now()     PS2: ps2sdk's T2 system time, in bus clock ticks (147.456 MHz); T2 counts every
//             256th tick, so it moves in 1.74 us steps. PC: nanoseconds. Monotonic from an
//             arbitrary start; never wraps. Any thread, but not a PS2 interrupt handler (it
//             disables and re-enables interrupts).
//   cycles()  PS2: COP0 Count, in EE cycles (294.912 MHz): one mfc0, so it is fine in hot code
//             and interrupt handlers. PC: the low 32 bits of now(). It wraps (every 14.6 s on
//             the PS2, 4.29 s on a PC), so subtract two readings as u32, for spans shorter than
//             that.
//
// One declaration, one definition per platform (engine/ps2/time/time.cpp, engine/pc/time/time.cpp),
// except the PS2's cycles(), which is inline. The conversions do no 64-bit division or 64-bit
// integer to float conversion: both are libgcc calls on the EE, the second possibly through
// software double.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::time
{

#if EMBER_PLATFORM_PS2
constexpr u64 kTicksPerSecond = 147'456'000;  // the bus clock (ps2sdk's kBUSCLK)
constexpr u32 kCyclesPerSecond = 294'912'000; // the EE clock
#else                                         // EMBER_PLATFORM_PS2
constexpr u64 kTicksPerSecond = 1'000'000'000;
constexpr u32 kCyclesPerSecond = 1'000'000'000;
#endif                                        // EMBER_PLATFORM_PS2

u64 now();

#if EMBER_PLATFORM_PS2
inline u32 cycles()
{
    u32 count;
    asm volatile("mfc0 %0, $9" : "=r"(count)); // COP0 register 9: Count
    return count;
}
#else  // EMBER_PLATFORM_PS2
inline u32 cycles()
{
    return static_cast<u32>(now());
}
#endif // EMBER_PLATFORM_PS2

namespace detail
{

// A u64 as f32 from its two halves: u32 to f32 is inline on the EE, u64 to f32 is a libgcc call.
inline f32 u64_to_f32(u64 value)
{
    return static_cast<f32>(static_cast<u32>(value >> 32)) * 4294967296.0f + static_cast<f32>(static_cast<u32>(value));
}

} // namespace detail

// Divisions by exact constants, so whole units convert exactly (kTicksPerSecond ticks is 1 s).
inline f32 ticks_to_seconds(u64 ticks)
{
    return detail::u64_to_f32(ticks) / static_cast<f32>(kTicksPerSecond);
}

inline f32 ticks_to_ms(u64 ticks)
{
    return detail::u64_to_f32(ticks) / static_cast<f32>(kTicksPerSecond / 1000);
}

// Exact for every u32 (no 32-bit product, unlike ps2sdk's TimerUSec2BusClock, which wraps at 30 s).
inline u64 ms_to_ticks(u32 ms)
{
    return static_cast<u64>(ms) * (kTicksPerSecond / 1000);
}

inline f32 cycles_to_us(u32 cycles)
{
    return static_cast<f32>(cycles) * 1000.0f / static_cast<f32>(kCyclesPerSecond / 1000);
}

inline f32 cycles_to_ms(u32 cycles)
{
    return static_cast<f32>(cycles) / static_cast<f32>(kCyclesPerSecond / 1000);
}

} // namespace ember::time
