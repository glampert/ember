// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: gpu_decode.hpp
// Brief: Decoders for the graphics path dumps (engine/debug/gpu.hpp, D-52): the EE's DMA, VIF1, GIF,
//        VU and GS register fields, VIFcodes, DMA tags, GIF packets and the trail of a DMA chain.
//        Pure: they read words they are given and write text into a buffer, so they run and are
//        tested on both platforms; the PS2 side reads the hardware.
//
// Bit layouts are the EE User's Manual's (DMAC, VIF, GIF chapters) and the VU User's Manual's.
// Every register is printed raw as well as decoded, so a decode that drifts from the hardware still
// leaves the number it was read from (quake2-ps2's rule).
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

#include <span>

namespace ember::debug::gpu
{

// VU1 data memory: 16 KiB.
constexpr u32 kVu1DataQwords = 1024;

// Text output: every format_* writes a NUL-terminated line (or lines) into out, truncating, and
// returns the characters written.

usize format_d1_chcr(u32 chcr, u32 madr, u32 qwc, u32 tadr, std::span<char> out);
usize format_d2_chcr(u32 chcr, u32 madr, u32 qwc, u32 tadr, std::span<char> out);
usize format_vif1_stat(u32 stat, std::span<char> out);
usize format_vif1_code(u32 code, u32 num, std::span<char> out);
usize format_gif_stat(u32 stat, std::span<char> out);
usize format_gif_tag(const u32 (&tag)[4], u32 count, std::span<char> out);
usize format_vpu_stat(u32 vpu_stat, std::span<char> out);
usize format_gs_csr(u32 csr, std::span<char> out);

// Whether the registers show the path still at work: VIF1's DMA running, VU1 running, or the GIF
// sending on a path or holding one open.
bool path_busy(u32 d1_chcr, u32 vpu_stat, u32 gif_stat);

// One VIFcode as text ("UNPACK V4-32 num 3 addr 2", "MSCAL 0", "DIRECT 12"). Returns how many of
// the words after it are its data rather than VIFcodes: STMASK takes one, STROW and STCOL four.
EMBER_COLD_FN u32 decode_vif_code(u32 code, std::span<char> out);

const char* dma_tag_name(u32 id);

// How a GIF packet ends, following its tags through the qwords given (4 words each).
enum class GifEnd : u8
{
    Complete,  // every packet ends with EOP inside the qwords
    NoEop,     // the last tag has no EOP: its path stays open
    ShortData, // a tag wants more data than follows: the GIF waits for it, holding its path
};

struct GifPacketInfo
{
    GifEnd end = GifEnd::Complete;
    u32 tags = 0;
    u32 packets = 0;   // closed by EOP
    u32 qwords = 0;    // walked; for first_packet_only, up to and including the first EOP's data
    u32 needed = 0;    // ShortData: the qwords the last tag wants
    u32 available = 0; // ShortData: the qwords that follow it
};

// An XGKICK sends one packet (the GIF stops at its first EOP): first_packet_only stops there. A
// DIRECT block may hold several, and its last one must end inside it.
EMBER_COLD_FN GifPacketInfo walk_gif_packet(std::span<const u32> words, bool first_packet_only);
EMBER_COLD_FN usize format_gif_packet(const GifPacketInfo& info, std::span<char> out);

// The trail of tags a DMA chain took from its first qword to stop_qword (where D1_TADR stopped):
// CNT and END step past their data, NEXT jumps to its address, REF and REFS step one qword. Every
// step must go forward and stay in the chain, which also bounds the walk.
constexpr u32 kMaxTrailTags = 64;

struct ChainTrail
{
    u32 tags[kMaxTrailTags] = {}; // qword indexes, oldest first, the last `kept` of `walked`
    u32 kept = 0;
    u32 walked = 0;
    const char* stopped = nullptr; // why the walk ended before stop_qword; null if it got there
    s32 last_mscal = -1;           // the last MSCAL/MSCALF address on the way, -1 if none
    s32 last_mscal_qword = -1;
};

// chain_address is the EE address of words[0]; a NEXT's address is physical (the low 28 bits).
EMBER_COLD_FN void walk_chain_trail(std::span<const u32> chain, u32 chain_address, u32 stop_qword, u32 keep, ChainTrail& out);

// One tag of a trail: id, QWC, ADDR, its two VIFcodes and, for a DIRECT whose payload follows the
// tag, how the GIF packet in it ends.
EMBER_COLD_FN usize format_chain_tag(std::span<const u32> chain, u32 qword, bool at_tadr, std::span<char> out);

// Qwords as hex rows, "  <index>: w0 w1 w2 w3\n", numbered from first_qword. Returns the qwords
// formatted: as many whole rows as fit.
EMBER_COLD_FN u32 format_qword_rows(std::span<const u32> words, u32 first_qword, std::span<char> out);

} // namespace ember::debug::gpu
