// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: Ember's first sample: logs, then hands over to the platform code.
//        PC:  hello-triangle [--frames N]   (N = 0 runs until the window closes)
// ================================================================================================

#include "hello.hpp"

#include "ember/engine/config.hpp"
#include "ember/engine/log.hpp"

#include <cstdlib>
#include <cstring>

int main(int argc, char** argv)
{
    using namespace ember;

    log::info(log::Channel::Game, "Hello from Ember! (%s, %s)", kPlatformName, kBuildConfigName);

    u32 max_frames = 0;

#if EMBER_PLATFORM_PC
    for (int i = 1; i + 1 < argc; ++i)
    {
        if (std::strcmp(argv[i], "--frames") == 0)
        {
            max_frames = static_cast<u32>(std::strtoul(argv[i + 1], nullptr, 10));
        }
    }
#else
    (void)argc;
    (void)argv;
#endif

    const int exit_code = hello_triangle::run(max_frames);
    log::info(log::Channel::Game, "Goodbye (exit code %d)", exit_code);
    return exit_code;
}
