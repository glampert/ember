// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: mips_unwind.hpp
// Brief: EE call stack unwinding by MIPS prologue scanning (core.md §2, D-51). Pure: it reads the
//        code and the stack through memory images, so the same walk runs on the PS2 over real
//        memory and in the unit tests on both platforms over synthetic instructions.
//
// Derived from quake2-ps2: src/ps2/debug/stack_trace.cpp (the backward prologue scan, multi-step
// frames, the delay-slot spill, register-sized frames as undecodable). What changed: the walk takes
// its code and stack as images, and a stack read outside the stack image ends the walk instead of
// faulting (quake2-ps2 relied on the exception handler's retry stage for that).
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

#include <span>

namespace ember::debug
{

// A range of EE memory seen as 32-bit words: base is the address of words[0].
struct MemoryImage
{
    u32 base = 0;
    std::span<const u32> words;

    // The word at address, if address is 4-aligned and inside the image.
    bool read(u32 address, u32& out) const;
    bool contains(u32 address) const;
};

// Walks up from a (pc, $sp) pair that belongs to one live frame and writes one address per caller
// frame into frames, innermost first: each is the call instruction (the return address - 8), so
// addr2line names the calling line. pc's own function is not written; the caller adds it when it
// wants it (an exception's EPC).
//
// The walk stops rather than guess: at a frame it cannot decode, a return address of 0 (crt0 enters
// main with $ra spilled as 0) or outside the code image, a $ra slot outside the stack image, or
// when frames is full.
u32 walk_stack(const MemoryImage& code, const MemoryImage& stack, u32 pc, u32 sp, std::span<u32> frames);

// walk_stack from a CPU exception, which can strike where no frame exists: in a leaf function, or
// on a path GCC shrink-wrapped before the function opens its frame. Then $ra still holds the
// return address and $sp the caller's frame, and the backward scan would run into the function
// before. The register $ra tells: when the call it returns from targets the faulting function, the
// first frame is that call and the walk goes on from the caller.
u32 walk_fault(const MemoryImage& code, const MemoryImage& stack, u32 pc, u32 sp, u32 ra, std::span<u32> frames);

} // namespace ember::debug
