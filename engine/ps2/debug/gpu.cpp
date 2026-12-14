// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: gpu.cpp
// Brief: The graphics path dumps on the EE (engine/debug/gpu.hpp, EMBER_ENABLE_GPU_DUMP): the
//        hardware reads behind the shared decoders (engine/debug/gpu_decode.hpp).
//
// Derived from quake2-ps2: src/ps2/debug/pipeline_dump.cpp (the register reads, VU1 data memory,
// the GIF tag read under PSE) and src/ps2/renderer/cmd_buffer.cpp (ReportPipelineHang and
// DumpChainPosition: the qwords around D1_TADR and the trail behind it). Notes:
//   - VU1 data memory is read once into a snapshot when a dump starts, so the packet decode, the
//     batch header and the hex rows all describe the same moment. The EE sees it at 0x1100C000:
//     ps2sdk's VU1_MEM1_START and VU1_MICROMEM1_START disagree with the EE memory map on which of
//     the two is which, so the map's address is used.
//   - The GIF's tag registers are readable only while the GIF is paused (GIF_CTRL.PSE, EE User's
//     Manual); PCSX2 does not care, so an unpaused read could pass in the emulator and be junk on
//     a console. It is resumed after.
//   - Every line goes through log::write_always: on a console the log file is the only record,
//     and it must hold the dump whatever the filters say. VU1 rows go 8 to a write, since each
//     write is a log-file open, append and close (~23 ms over USB) and the memory is 1024 rows.
// ================================================================================================

#include "ember/engine/debug/gpu.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/debug/gpu_decode.hpp"
#include "ember/engine/log.hpp"

#include <cstdarg>
#include <cstdio>
#include <ee_regs.h>

#if EMBER_ENABLE_GPU_DUMP

namespace ember::debug::gpu
{
namespace
{

constexpr u32 kVu1DataAddress = 0x1100C000u;
constexpr u32 kGsCsrAddress = 0x12001000u;

constexpr u32 kGifCtrlPause = 1u << 3; // GIF_CTRL.PSE
constexpr u32 kCop0StatusCu2 = 1u << 30;

// Rows of VU1 memory per log write.
constexpr u32 kRowsPerWrite = 8;

// The qwords of the chain around D1_TADR shown raw, and the tags of the trail shown decoded.
constexpr u32 kChainQwordsBehind = 8;
constexpr u32 kChainQwordsAhead = 2;
constexpr u32 kTrailTags = 32;

static Context s_context;
static Fault s_fault = Fault::None;

// Set by the first dump: report_stall's dump is not repeated by the crash report it ends in.
static bool s_dumped = false;

alignas(16) static u32 s_vu1[kVu1DataQwords * 4];
static bool s_vu1_taken = false;

static ChainTrail s_trail;

EMBER_COLD_FN void line(const char* text)
{
    log::write_always(log::Level::Fatal, log::Channel::Core, "%s", text);
}

EMBER_COLD_FN EMBER_PRINTF_FMT(1, 2) void linef(const char* fmt, ...)
{
    char text[log::kMaxLineLength];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    line(text);
}

u32 reg(u32 address)
{
    return *reinterpret_cast<volatile u32*>(address);
}

// VPU-STAT is VU0's control register 29, read in macro mode: it needs COP2, without which cfc2
// would fault and turn the dump into an exception report.
bool read_vpu_stat(u32& out)
{
    u32 cop0_status = 0;
    asm volatile("mfc0 %0, $12" : "=r"(cop0_status));
    if ((cop0_status & kCop0StatusCu2) == 0)
    {
        return false;
    }

    asm volatile("cfc2 %0, $29" : "=r"(out));
    return true;
}

EMBER_COLD_FN void take_vu1_snapshot()
{
    const volatile u32* const memory = reinterpret_cast<const volatile u32*>(kVu1DataAddress);
    for (u32 i = 0; i < kVu1DataQwords * 4; ++i)
    {
        s_vu1[i] = memory[i];
    }
    s_vu1_taken = true;
}

std::span<const u32> vu1_words(u32 first_qword, u32 count)
{
    if (!s_vu1_taken)
    {
        take_vu1_snapshot();
    }

    const u32 first = first_qword < kVu1DataQwords ? first_qword : kVu1DataQwords;
    const u32 last = count < kVu1DataQwords - first ? first + count : kVu1DataQwords;
    return { s_vu1 + first * 4, (last - first) * 4 };
}

// Rows of qwords, kRowsPerWrite to a log write, the last newline of each write dropped.
EMBER_COLD_FN void log_rows(std::span<const u32> words, u32 first_qword)
{
    char text[kRowsPerWrite * 48];
    const u32 qwords = static_cast<u32>(words.size() / 4);
    for (u32 at = 0; at < qwords; at += kRowsPerWrite)
    {
        const u32 rows = qwords - at < kRowsPerWrite ? qwords - at : kRowsPerWrite;
        format_qword_rows(words.subspan(at * 4, rows * 4), first_qword + at, text);

        usize length = 0;
        while (text[length] != '\0')
        {
            ++length;
        }
        if (length > 0 && text[length - 1] == '\n')
        {
            text[length - 1] = '\0';
        }
        line(text);
    }
}

// Where the DMAC stopped, as a place in the chain: the raw qwords around D1_TADR, then the trail
// of tags that led there, decoded. TADR is the next tag the DMAC reads, so the commands VIF1 was
// working through (unpacks, the MSCALs that ran them, DIRECT blocks for the GIF) sit behind it.
EMBER_COLD_FN void dump_chain()
{
    s_trail = ChainTrail{};
    s_trail.last_mscal = -1;

    const std::span<const Qword> chain = s_context.chain;
    if (chain.empty())
    {
        line("chain: the renderer registered none");
        return;
    }

    const u32 base = reinterpret_cast<u32>(chain.data()) & 0x0FFFFFFFu;
    const u32 size = static_cast<u32>(chain.size()) * 16u;
    const u32 tadr = reg(A_EE_D1_TADR) & 0x0FFFFFFFu;
    if (tadr < base || tadr >= base + size)
    {
        linef("chain: D1_TADR %08x is outside the renderer's chain (%08x, %u qwords)", tadr, base,
              static_cast<u32>(chain.size()));
        return;
    }

    const std::span<const u32> words{ static_cast<const u32*>(static_cast<const void*>(chain.data())),
                                      chain.size() * 4 };
    const u32 stop = (tadr - base) / 16u;
    const u32 first = stop > kChainQwordsBehind ? stop - kChainQwordsBehind : 0;
    const u32 end = stop + kChainQwordsAhead < chain.size() ? stop + kChainQwordsAhead : static_cast<u32>(chain.size());

    linef("chain: %u qwords at %08x, D1_TADR at qword %u; qwords %u-%u:", static_cast<u32>(chain.size()), base, stop,
          first, end - 1);
    log_rows(words.subspan(first * 4, (end - first) * 4), first);

    walk_chain_trail(words, reinterpret_cast<u32>(chain.data()), stop, kTrailTags, s_trail);
    linef("chain trail, the last %u of %u tags from qword 0 to D1_TADR%s%s:", s_trail.kept, s_trail.walked,
          s_trail.stopped != nullptr ? "; the walk " : "", s_trail.stopped != nullptr ? s_trail.stopped : "");

    char text[384];
    for (u32 i = 0; i < s_trail.kept; ++i)
    {
        format_chain_tag(words, s_trail.tags[i], s_trail.tags[i] == stop, text);
        line(text);
    }

    if (s_trail.last_mscal >= 0)
    {
        linef("chain: the last MSCAL before D1_TADR is %d, in the tag at qword %d", s_trail.last_mscal,
              s_trail.last_mscal_qword);
    }
    else
    {
        line("chain: no MSCAL before D1_TADR: the last microprogram ran from an earlier chain");
    }
}

EMBER_COLD_FN void dump_everything(const char* why)
{
    s_dumped = true;
    take_vu1_snapshot();

    dump_registers(why);
    dump_chain();
    if (s_context.describe_vu1 != nullptr)
    {
        s_context.describe_vu1(s_trail.last_mscal);
    }
    dump_vu1_data("all of it", 0, kVu1DataQwords);
    line("=== end of the graphics path dump ===");
}

} // namespace

void set_context(const Context& context)
{
    s_context = context;
}

void set_chain(std::span<const Qword> chain)
{
    s_context.chain = chain;
}

bool path_busy()
{
    u32 vpu_stat = 0;
    read_vpu_stat(vpu_stat);
    return gpu::path_busy(reg(A_EE_D1_CHCR), vpu_stat, reg(A_EE_GIF_STAT));
}

EMBER_COLD_FN void dump_registers(const char* why)
{
    char text[384];
    linef("=== graphics path: %s ===", why);

    format_d1_chcr(reg(A_EE_D1_CHCR), reg(A_EE_D1_MADR), reg(A_EE_D1_QWC), reg(A_EE_D1_TADR), text);
    line(text);
    format_vif1_stat(reg(A_EE_VIF1_STAT), text);
    line(text);
    format_vif1_code(reg(A_EE_VIF1_CODE), reg(A_EE_VIF1_NUM), text);
    line(text);
    linef("VIF1_ERR %08x VIF1_MARK %08x BASE=%u OFST=%u TOPS=%u TOP=%u ITOP=%u", reg(A_EE_VIF1_ERR),
          reg(A_EE_VIF1_MARK), reg(A_EE_VIF1_BASE), reg(A_EE_VIF1_OFST), reg(A_EE_VIF1_TOPS), reg(A_EE_VIF1_TOP),
          reg(A_EE_VIF1_ITOP));

    u32 vpu_stat = 0;
    if (read_vpu_stat(vpu_stat))
    {
        format_vpu_stat(vpu_stat, text);
        line(text);
    }
    else
    {
        line("VPU_STAT unreadable: this thread cannot use COP2");
    }

    format_d2_chcr(reg(A_EE_D2_CHCR), reg(A_EE_D2_MADR), reg(A_EE_D2_QWC), reg(A_EE_D2_TADR), text);
    line(text);
    format_gif_stat(reg(A_EE_GIF_STAT), text);
    line(text);

    *R_EE_GIF_CTRL = kGifCtrlPause;
    const u32 tag[4] = { reg(A_EE_GIF_TAG0), reg(A_EE_GIF_TAG1), reg(A_EE_GIF_TAG2), reg(A_EE_GIF_TAG3) };
    const u32 count = reg(A_EE_GIF_CNT);
    const u32 p3_tag = reg(A_EE_GIF_P3TAG);
    const u32 p3_count = reg(A_EE_GIF_P3CNT);
    *R_EE_GIF_CTRL = 0;

    format_gif_tag(tag, count, text);
    line(text);
    linef("GIF_P3TAG %08x NLOOP=%u EOP=%u GIF_P3CNT %08x (PATH3's interrupted image)", p3_tag, p3_tag & 0x7FFFu,
          (p3_tag >> 15) & 1u, p3_count);

    format_gs_csr(static_cast<u32>(*reinterpret_cast<volatile u64*>(kGsCsrAddress)), text);
    line(text);
}

EMBER_COLD_FN void dump_vu1_data(const char* what, u32 first_qword, u32 count)
{
    const std::span<const u32> words = vu1_words(first_qword, count);
    const u32 qwords = static_cast<u32>(words.size() / 4);
    const u32 first = first_qword < kVu1DataQwords ? first_qword : kVu1DataQwords;
    linef("VU1 data memory, %s (qwords %u-%u):", what, first, first + qwords - (qwords > 0 ? 1 : 0));
    log_rows(words, first);
}

EMBER_COLD_FN void dump_vu1_gif_packet(const char* what, u32 qword, u32 max_qwords)
{
    if (qword >= kVu1DataQwords)
    {
        linef("VU1 GIF packet, %s: qword %u is outside VU1 data memory", what, qword);
        return;
    }

    const std::span<const u32> words = vu1_words(qword, max_qwords);
    char text[192];
    format_gif_packet(walk_gif_packet(words, true), text);
    linef("VU1 GIF packet, %s (qword %u, %u qwords): %s", what, qword, static_cast<u32>(words.size() / 4), text);
}

u32 vu1_data_word(u32 qword, u32 lane)
{
    if (qword >= kVu1DataQwords || lane > 3)
    {
        return 0;
    }
    return vu1_words(qword, 1)[lane];
}

[[noreturn]] EMBER_COLD_FN void report_stall(const char* what)
{
    dump_everything(what);
    fatal_error("renderer stalled: %s (see the graphics path dump above)", what);
}

EMBER_COLD_FN void dump_for_crash()
{
    if (s_dumped)
    {
        return;
    }

    if (path_busy())
    {
        dump_everything("busy at the crash");
        return;
    }

    s_dumped = true;
    dump_registers("idle at the crash");
}

void inject_fault(Fault fault)
{
    s_fault = fault;
}

Fault take_fault()
{
    const Fault fault = s_fault;
    s_fault = Fault::None;
    return fault;
}

} // namespace ember::debug::gpu

#endif // EMBER_ENABLE_GPU_DUMP
