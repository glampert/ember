// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: program_code.hpp
// Brief: VUSL_DECLARE_PROGRAM, for the headers oxide-vusl generates: include this before any
//        "vu/<name>.vusl.hpp". Each generated header expands the macro once at global scope, after
//        its vusl::<name> namespace, with its #pragma program (or #pragma library) name. The macro
//        declares the code's link symbols there and adds vusl::<name>::code(), the code as whole
//        qwords, so nothing else names <name>_CodeStart or <name>_CodeEnd:
//
//   #include "ember/engine/ps2/gfx/vu/program_code.hpp"
//   #include "vu/static_test.vusl.hpp"
//   const std::span<const Qword> code = vusl::StaticTest::code();
//
// The symbols are declared at global scope: an extern "C" inside an anonymous namespace gets
// internal linkage and does not resolve against the VU object (vu-microprograms.md).
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

#include <span>

namespace ember::gfx::vu::detail
{

// The code between two link symbols, rounded up to whole qwords: MPG moves qwords, and an odd
// instruction count leaves the section's padding in the last one.
inline std::span<const Qword> code_span(const u32* begin, const u32* end)
{
    const usize bytes = static_cast<usize>(end - begin) * sizeof(u32);
    return { static_cast<const Qword*>(static_cast<const void*>(begin)), (bytes + 15) / 16 };
}

} // namespace ember::gfx::vu::detail

// Token pasting only: `name` is an identifier, so it cannot be parenthesized.
#define VUSL_DECLARE_PROGRAM(name)                                                      \
    extern "C" ::ember::u32 name##_CodeStart __attribute__((section(".vutext")));       \
    extern "C" ::ember::u32 name##_CodeEnd __attribute__((section(".vutext")));         \
    namespace vusl::name                                                                \
    {                                                                                   \
    inline std::span<const ::ember::Qword> code()                                       \
    {                                                                                   \
        return ::ember::gfx::vu::detail::code_span(&name##_CodeStart, &name##_CodeEnd); \
    }                                                                                   \
    }
