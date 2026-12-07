// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: host.hpp
// Brief: PS2 only: whether host: answers (PCSX2's HostFs, ps2link), asked through ROM FILEIO
//        before any IOP module starts. sys::boot uses it to pick the boot profile when argv[0]
//        names no device (engine/ps2/sys/boot.cpp).
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

#if !EMBER_PLATFORM_PS2
    #error "engine/ps2/sys/fs/host.hpp is PS2 only"
#endif // !EMBER_PLATFORM_PS2

namespace ember::sys::fs::detail
{

bool host_answers();

} // namespace ember::sys::fs::detail
