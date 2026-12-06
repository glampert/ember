// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: irx.hpp
// Brief: Access to IOP modules embedded with ember_embed_irx() (cmake/EmberIrx.cmake).
//
//   EMBER_DECLARE_IRX(libsd);                  // at namespace scope, once per module
//   const auto image = EMBER_IRX_IMAGE(libsd); // { data, size }; { nullptr, 0 } if not embedded
//
// The symbols are weak: an executable that does not embed a module still links, and its image is
// empty. Every game and test executable embeds the storage set (EMBER_BOOT_IRX_MODULES), which
// sys::iop::ModuleManager starts (module_manager.hpp).
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::sys::iop
{

struct IrxImage
{
    const u8* data; // 64-byte aligned (SifExecModuleBuffer DMAs it); nullptr when not embedded
    u32 size;
};

} // namespace ember::sys::iop

#define EMBER_DECLARE_IRX(name)                                            \
    extern "C" const ::ember::u8 ember_irx_##name[] __attribute__((weak)); \
    extern "C" const ::ember::u8 ember_irx_##name##_end[] __attribute__((weak))

#define EMBER_IRX_IMAGE(name)                                                                  \
    ::ember::sys::iop::IrxImage                                                                \
    {                                                                                          \
        ember_irx_##name, static_cast<::ember::u32>(ember_irx_##name##_end - ember_irx_##name) \
    }
