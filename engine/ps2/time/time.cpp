// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: time.cpp
// Brief: time::now() on PS2: ps2sdk's T2 system time. Linking GetTimerSystemTime also links the
//        startup hook that runs InitTimer(2), so the clock runs from before main.
// ================================================================================================

#include "ember/engine/time/time.hpp"

#include <timer.h>

namespace ember::time
{

static_assert(kTicksPerSecond == kBUSCLK, "now() counts bus clock ticks");

u64 now()
{
    return GetTimerSystemTime();
}

} // namespace ember::time
