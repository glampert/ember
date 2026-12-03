// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: test_main.cpp
// Brief: main() for unit-test executables (see cmake/EmberTests.cmake).
//        PC: `ember-unit-tests [filter]` runs the tests whose "Suite.Name" contains the filter.
//        PS2: runs everything; ember-run reads the markers from PCSX2's log.
// ================================================================================================

#include "ember/engine/mem/mem.hpp"
#include "ember/engine/test/test.hpp"

#if EMBER_PLATFORM_PS2
    #include <kernel.h>
#endif // EMBER_PLATFORM_PS2

int main(int argc, char** argv)
{
    ember::mem::enter_main();

    const char* filter = (argc > 1) ? argv[1] : nullptr;

#if EMBER_PLATFORM_PS2
    // argv[1] on the EE is whatever the loader passed (PCSX2 gives the ELF path only).
    filter = nullptr;
#endif // EMBER_PLATFORM_PS2

    const auto result = ember::test::run_all(filter);

#if EMBER_PLATFORM_PS2
    // Returning would hand the console back to the loader; stay put so the log is complete.
    // ember-run stops the emulator once it has seen the summary line.
    (void)result;
    for (;;)
    {
        SleepThread();
    }
#else  // EMBER_PLATFORM_PS2
    return result.ok() ? 0 : 1;
#endif // EMBER_PLATFORM_PS2
}
