// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: time.cpp
// Brief: time::now() on PC, in nanoseconds: macOS CLOCK_UPTIME_RAW, Linux CLOCK_MONOTONIC,
//        Windows QueryPerformanceCounter.
// ================================================================================================

#include "ember/engine/time/time.hpp"

#if EMBER_PLATFORM_WINDOWS
    #define WIN32_LEAN_AND_MEAN
    #define NOMINMAX
    #include <windows.h>
#else // EMBER_PLATFORM_WINDOWS
    #include <time.h>
#endif // EMBER_PLATFORM_WINDOWS

namespace ember::time
{

static_assert(kTicksPerSecond == 1'000'000'000, "now() counts nanoseconds on PC");

u64 now()
{
#if EMBER_PLATFORM_WINDOWS
    LARGE_INTEGER counter;
    LARGE_INTEGER frequency;
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&frequency);

    // Whole seconds and the remainder apart, so the product cannot overflow.
    const u64 count = static_cast<u64>(counter.QuadPart);
    const u64 per_second = static_cast<u64>(frequency.QuadPart);
    return (count / per_second) * kTicksPerSecond + (count % per_second) * kTicksPerSecond / per_second;
#elif EMBER_PLATFORM_MACOS
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#else  // EMBER_PLATFORM_LINUX
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<u64>(now.tv_sec) * kTicksPerSecond + static_cast<u64>(now.tv_nsec);
#endif // EMBER_PLATFORM_*
}

} // namespace ember::time
