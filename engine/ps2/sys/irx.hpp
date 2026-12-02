// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: irix.hpp
// Brief: Access to IOP modules embedded with ember_embed_irx() (cmake/EmberIrx.cmake).
//
//   EMBER_DECLARE_IRX(libsd);                  // at namespace scope, once per module
//   const auto image = EMBER_IRX_IMAGE(libsd); // { data, size }
//
// The module manager that starts them (ember::sys::iop::ModuleManager) arrives in milestone M2.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::sys::iop
{

struct IrxImage
{
    const u8* data; // 64-byte aligned (SifExecModuleBuffer DMAs whole cache lines)
    u32 size;
};

} // namespace ember::sys::iop

#define EMBER_DECLARE_IRX(name)                      \
    extern "C" const ::ember::u8 ember_irx_##name[]; \
    extern "C" const ::ember::u8 ember_irx_##name##_end[]

#define EMBER_IRX_IMAGE(name)                                                                  \
    ::ember::sys::iop::IrxImage                                                                \
    {                                                                                          \
        ember_irx_##name, static_cast<::ember::u32>(ember_irx_##name##_end - ember_irx_##name) \
    }
