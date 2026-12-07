// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: test_main.cpp
// Brief: main() for unit-test executables (see cmake/EmberTests.cmake).
//        `--filter X` runs the tests whose "Suite.Name" contains X, on both platforms
//        (`ember-run test x.elf -- --filter X` passes it to PCSX2 through -gameargs). PC also
//        takes the filter as the first argument: `ember-unit-tests X`.
//        PS2: ember-run reads the markers from PCSX2's log. `--boot-profile` works as for games.
//        fs's data/ and user/ are the executable's folder (host: under PCSX2); with
//        `--data-probe X`, where X is found (a drive image's marker, scripts/make_*_image.py).
// ================================================================================================

#include "ember/engine/mem/mem.hpp"
#include "ember/engine/sys/boot.hpp"
#include "ember/engine/sys/fs.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

namespace
{

// The argument after `name`, or null. Scans from argv[0]: PCSX2's -gameargs passes the
// arguments with no program name first.
const char* argument_after(int argc, char** argv, const char* name)
{
    for (int i = 0; i + 1 < argc; ++i)
    {
        if (std::strcmp(argv[i], name) == 0)
        {
            return argv[i + 1];
        }
    }

    return nullptr;
}

const char* parse_filter(int argc, char** argv)
{
    if (const char* filter = argument_after(argc, argv, "--filter"))
    {
        return filter;
    }

#if EMBER_PLATFORM_PC
    if (argc > 1 && std::strncmp(argv[1], "--", 2) != 0)
    {
        return argv[1];
    }
#endif // EMBER_PLATFORM_PC

    return nullptr;
}

} // namespace

int main(int argc, char** argv)
{
    ember::mem::enter_main();

    // The IOP boot, as a game's (HostFs under PCSX2). The boot data stays held: the IOP tests
    // start embedded modules and release it themselves.
    if (!ember::sys::boot(argc, argv))
    {
        return 1;
    }

    // data/ and user/ at the executable's folder (host: under PCSX2), where the fs tests write, or
    // on the drive holding --data-probe.
    ember::sys::fs::Config fs_config;
    fs_config.data_probe = argument_after(argc, argv, "--data-probe");
    ember::sys::fs::init(fs_config);

    const auto result = ember::test::run_all(parse_filter(argc, argv));

#if EMBER_PLATFORM_PS2
    // Returning would hand the console back to the loader; stay put so the log is complete.
    // ember-run stops the emulator once it has seen the summary line.
    (void)result;
    ember::sys::sleep_forever();
#else  // EMBER_PLATFORM_PS2
    return result.ok() ? 0 : 1;
#endif // EMBER_PLATFORM_PS2
}
