// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: gpu.hpp
// Brief: Graphics path dumps (core.md §2, D-52): EMBER_ENABLE_GPU_DUMP, PS2 only. What sits between
//        the EE and the frame buffer when a frame stops finishing: the VIF1 and GIF DMA channels,
//        VIF1, VU1's run state, the GIF and the GS, raw and decoded; the trail of DMA tags that led
//        to where the chain stopped; the running program's GS packet; and VU1 data memory.
//
// The renderer's waits give up after about a second and call report_stall(), which dumps it all
// and ends in a fatal crash report. A crash report (engine/debug/crash.hpp) adds the registers,
// and the rest when they show the path still busy. Everything goes to the log through every sink.
// With the switch off (Release by default, and always on PC) the functions are empty stubs and the
// renderer's waits have no deadline.
//
// What the registers answer, in order of how often they are the answer (quake2-ps2):
//   - VIF1_STAT VEW: VIF1 waits on a microprogram that is not ending; VPU_STAT says whether VU1 is
//     still running or stalled handing a packet to the GIF.
//   - GIF_STAT OPH/APATH: a path is open, a GS packet has not reached EOP.
//   - D1_CHCR STR: the DMA chain itself has not finished.
// ================================================================================================
#pragma once

#include "ember/engine/qword.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::debug::gpu
{

// The renderer's view, for the dumps.
struct Context
{
    // The VIF1 chain buffer: the trail walks it from its first qword to D1_TADR.
    std::span<const Qword> chain;

    // Names the program that ran last and decodes its batch and GS packet from VU1 data memory
    // (dump_vu1_data, dump_vu1_gif_packet). last_mscal is the trail's last MSCAL address, -1 if the
    // chain had none before D1_TADR.
    void (*describe_vu1)(s32 last_mscal) = nullptr;
};

// Broken packets for samples/crash-test: the renderer sends one at its next submit, through its
// own path, so its waits meet a real stall.
enum class Fault : u8
{
    None,
    GifPacketOpen, // a DIRECT whose GIF tag wants more data than follows: PATH2 stays open
    Vu1Loop,       // a microprogram that branches to itself: VU1 never ends
};

#if EMBER_ENABLE_GPU_DUMP

// The renderer, at init; a default Context at shutdown.
void set_context(const Context& context);

// The chain just kicked, for the trail: the display list points it at each chain it sends.
void set_chain(std::span<const Qword> chain);

// A wait that gave up: the registers, the chain's trail, the program's work, all of VU1 data
// memory, then fatal_error("renderer stalled: <what>"), which adds the call stack and the screen.
[[noreturn]] EMBER_COLD_FN void report_stall(const char* what);

// The crash report's part (crash_report.cpp), before the debug screen resets the paths: the
// registers, and the rest when they show the path busy. Nothing again after report_stall's dump.
EMBER_COLD_FN void dump_for_crash();

// Whether VIF1's DMA, VU1 or the GIF is still at work.
bool path_busy();

// The pieces, for a renderer's describe_vu1. Qword addresses are clamped to VU1 data memory.
EMBER_COLD_FN void dump_registers(const char* why);
EMBER_COLD_FN void dump_vu1_data(const char* what, u32 first_qword, u32 count);
EMBER_COLD_FN void dump_vu1_gif_packet(const char* what, u32 qword, u32 max_qwords);

// One word of VU1 data memory (lane 0-3), 0 outside it: for reading a batch header.
u32 vu1_data_word(u32 qword, u32 lane);

void inject_fault(Fault fault);

// The renderer's side of inject_fault: the fault to send, cleared by the read.
Fault take_fault();

#else // EMBER_ENABLE_GPU_DUMP

EMBER_FORCEINLINE void set_context(const Context& /*context*/) {}
EMBER_FORCEINLINE void set_chain(std::span<const Qword> /*chain*/) {}
EMBER_FORCEINLINE void dump_for_crash() {}
EMBER_FORCEINLINE bool path_busy()
{
    return false;
}

EMBER_FORCEINLINE void dump_registers(const char* /*why*/) {}
EMBER_FORCEINLINE void dump_vu1_data(const char* /*what*/, u32 /*first_qword*/, u32 /*count*/) {}
EMBER_FORCEINLINE void dump_vu1_gif_packet(const char* /*what*/, u32 /*qword*/, u32 /*max_qwords*/) {}
EMBER_FORCEINLINE u32 vu1_data_word(u32 /*qword*/, u32 /*lane*/)
{
    return 0;
}

EMBER_FORCEINLINE void inject_fault(Fault /*fault*/) {}
EMBER_FORCEINLINE Fault take_fault()
{
    return Fault::None;
}

#endif // EMBER_ENABLE_GPU_DUMP

} // namespace ember::debug::gpu
