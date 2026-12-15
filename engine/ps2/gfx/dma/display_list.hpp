// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: display_list.hpp
// Brief: The display list (rendering.md §1.2): a frame's VIF1 chain, built in the scratchpad and
//        drained into a main-RAM ChainRing. Host-safe: the scratchpad and the drain are handed in,
//        so the unit tests build chains on both platforms with a memcpy for the DMA.
//
//   list.begin(ring);
//   gs::GifWriter writer = list.begin_direct(32);   // PATH2 GIF data
//   ... writer.begin_ad(); writer.set(...); writer.end_ad(); ...
//   list.end_direct(writer);
//   std::span<Qword> data = list.unpack(vif::UnpackFormat::V4_32, 8, 0);  // CNT payload, filled in place
//   list.mscal(0);
//   const Qword* chain = list.close();              // FLUSH, FINISH, END; drained; kick it on VIF1
//
// Tags and their payloads are written into one half of the scratchpad while the other drains (on
// PS2 by fromSPR DMA, channel 8). The EE never writes the ring, so a chain needs no D-cache
// write-back. Tags are CNT, REF and END, so the drained chain is position independent. Every
// reservation leaves room for the chain's terminator; a ring that cannot hold the next one calls
// the restart hook, which kicks what is built, waits for it and restarts the ring at offset 0
// (a "ring restart": costly on a console, sized away from measured peaks).
//
// Ported from doom3-bfg-ps2: src/ps2/renderer/dma_list.{h,cpp} (docs/reuse.md).
// ================================================================================================
#pragma once

#include "ember/engine/ps2/gfx/gs/gif.hpp"
#include "ember/engine/ps2/gfx/vif/vif.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::gfx::dma
{

// Main RAM a chain is drained into: 64-byte aligned, whole qwords; written only by the drain and
// read only by VIF1's DMA.
struct ChainRing
{
    std::span<Qword> qwords;
};

// Moves a filled scratchpad half into the ring. start() may return before the copy is done (the
// fromSPR DMA); wait() returns once it is. One drain is in flight at a time.
struct DrainHook
{
    void (*start)(void* user, const Qword* half, u32 qwords, Qword* destination) = nullptr;
    void (*wait)(void* user) = nullptr;
    void* user = nullptr;
};

// Called when the ring cannot hold the next reservation: kick the chain built so far (close()),
// wait for it, then restart_ring().
struct RestartHook
{
    void (*restart)(void* user) = nullptr;
    void* user = nullptr;
};

struct DisplayListCounters
{
    u32 spr_drains = 0;      // scratchpad halves drained
    u32 ring_restarts = 0;   // full rings kicked and restarted mid-frame
    u32 peak_ring_bytes = 0; // the most of a ring one frame used
};

class DisplayList final
{
public:
    // Every chain ends with CNT { FLUSH, DIRECT 2 }, an A+D GIF tag and FINISH, then END.
    static constexpr u32 kTerminatorQwords = 4;

    DisplayList() = default;
    DisplayList(const DisplayList&) = delete;
    DisplayList& operator=(const DisplayList&) = delete;

    // `scratchpad`: two equal halves of whole qwords (16 KiB on PS2), written only by the list.
    void init(std::span<Qword> scratchpad, DrainHook drain, RestartHook restart);

    // Starts a chain at offset 0 of `ring`. The previous chain must be closed.
    void begin(ChainRing& ring);

    // ---- Commands: each reserves its own room ----

    // A CNT whose `qwords` of payload follow the tag (at most a half less the tag); filled by the
    // caller before the next command.
    std::span<Qword> cnt(u32 qwords, u32 vif0, u32 vif1);

    // GIF data over PATH2: a CNT with DIRECT, closed by end_direct (EOP on its last GIF tag; an
    // empty writer emits nothing). No other command until it is closed.
    gs::GifWriter begin_direct(u32 max_qwords);
    void end_direct(gs::GifWriter& writer);

    // An empty CNT carrying VIFcodes (FLUSH, MSCAL, ...).
    void vif_codes(u32 vif0, u32 vif1) { cnt(0, vif0, vif1); }
    void flush() { vif_codes(vif::kFlush, vif::kNop); }
    void flush_e() { vif_codes(vif::kFlushE, vif::kNop); }
    void flush_a() { vif_codes(vif::kFlushA, vif::kNop); }
    void mscal(u32 instruction) { vif_codes(vif::kNop, vif::mscal(instruction)); }

    // `vectors` of `format` unpacked at VU1 data `address`: the payload to fill (whole qwords).
    // `vif0` goes before the UNPACK (an STCYCL, or NOP). With UnpackAddress::AddTops, `address`
    // is an offset into the double-buffer half VIF1 is filling (TOPS), which the next MSCAL hands
    // the program as XTOP.
    std::span<Qword> unpack(vif::UnpackFormat format, u32 vectors, u32 address, u32 vif0 = vif::kNop,
                            vif::UnpackAddress mode = vif::UnpackAddress::Absolute);

    // `qwords` at `data` (16-byte aligned) sent in place; the caller writes them back from the
    // D-cache and keeps them unchanged until the chain's fence.
    void ref(const void* data, u32 qwords, u32 vif0, u32 vif1);

    // A microprogram loaded at `address` (in instructions): REFs of at most 256 instructions,
    // each behind its MPG, as ChainBuilder::mpg_upload.
    void mpg_upload(u32 address, std::span<const Qword> code);

    // ---- Chains ----

    // Ends the chain (FLUSH, FINISH, END), drains the scratchpad and waits for the drain. Returns
    // the chain's first tag, in the ring. Later commands start a new chain in the same ring.
    const Qword* close();

    // After a restart hook's kick has run: the ring is reused from offset 0.
    void restart_ring();

    // Commands were written since the last close().
    bool has_chain() const { return ring_used_qwords() != m_chain_start; }
    bool in_direct() const { return m_direct_tag != nullptr; }

    // Qwords of the ring written or about to be (drained plus pending).
    u32 ring_used_qwords() const { return m_ring_offset + m_used; }

    const DisplayListCounters& counters() const { return m_counters; }
    void reset_counters() { m_counters = {}; }
    void note_peak(u32 bytes)
    {
        m_counters.peak_ring_bytes = bytes > m_counters.peak_ring_bytes ? bytes : m_counters.peak_ring_bytes;
    }

private:
    // Room for `qwords` more plus the terminator; a ring without it is restarted.
    void ensure(u32 qwords);

    // `qwords` of contiguous scratchpad (a tag and its payload); a half that cannot hold them
    // drains first.
    Qword* reserve(u32 qwords);

    void store(Qword* at, u64 tag_lo, u32 vif0, u32 vif1);
    void drain();
    Qword* half_base() const { return m_scratchpad.data() + m_half * m_half_qwords; }

    std::span<Qword> m_scratchpad;
    DrainHook m_drain;
    RestartHook m_restart;
    u32 m_half_qwords = 0;

    ChainRing* m_ring = nullptr;
    u32 m_ring_offset = 0; // qwords drained into the ring
    u32 m_chain_start = 0; // ring offset of the chain the next close() ends
    u32 m_half = 0;
    u32 m_used = 0; // qwords written into the current half

    Qword* m_direct_tag = nullptr;
    u32 m_direct_capacity = 0;

    DisplayListCounters m_counters;
};

} // namespace ember::gfx::dma
