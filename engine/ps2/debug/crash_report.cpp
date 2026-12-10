// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: crash_report.cpp
// Brief: Crash reports on the EE (engine/debug/crash.hpp): fatal errors and failed asserts, and EE
//        CPU exceptions with EMBER_ENABLE_EXCEPTION_HANDLER.
//
// Derived from quake2-ps2: src/ps2/debug/exception_handler.cpp (the handler) and doom3-bfg-ps2:
// src/ps2/debug/crash_report.cpp (ReportFatalError, the stack's first frame, the report's layout).
// How the exception handler works:
//   - ps2sdk's libeedebug owns the hard part: it replaces the EE's level 1 exception vectors with a
//     stub that spills every register into an EE_RegFrame and calls a C handler per cause.
//   - That handler runs at exception level (EXL set, on libeedebug's stack), where nothing that
//     talks to the IOP works: printf and every SIF RPC need interrupts, and newlib faults first. So
//     it only copies what the report needs out of the frame, points the frame's EPC and $sp at
//     report_exception and returns. libeedebug reloads the frame and erets: the faulting thread
//     resumes in report_exception, on a stack of its own, as ordinary thread code that can log and
//     draw.
//   - A fault inside the report re-enters the handler, which goes by the stage: the retry leaves
//     the unwind out, and a fault in the retry stops for good.
// ================================================================================================

#include "ember/engine/debug/crash.hpp"

#include "ember/engine/debug/callstack.hpp"
#include "ember/engine/debug/gpu.hpp"
#include "ember/engine/debug/mips_unwind.hpp"
#include "ember/engine/debug/screen.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/sys/thread.hpp"

#include <kernel.h>

#if EMBER_ENABLE_EXCEPTION_HANDLER
    #include <ee_debug.h>
#endif

#include <cstdarg>
#include <cstdio>

#if EMBER_ENABLE_EXCEPTION_HANDLER || EMBER_ENABLE_CALLSTACK || EMBER_ENABLE_DEBUG_SCREEN

// The program's code (engine/ps2/linkfile.ld): a fault in it unwinds from EPC, one outside it from
// $ra.
extern "C" ember::u8 _ftext[];
extern "C" ember::u8 _etext[];

namespace ember::debug
{
namespace
{

// ------------------------------------------------------------------------------------------------
// The report

// Built whole, then logged line by line and drawn. Laid out for the debug screen: 64 columns.
static char s_report[2048];
static usize s_report_length = 0;

// Recorded by install_crash_handlers: a report from another thread stops this one.
static sys::ThreadId s_main_thread = 0;

// Set by the first fatal report: a fatal error while showing one only halts.
static bool s_fatal_reported = false;

constexpr Color kReportText = Color::opaque(255, 64, 64);
constexpr Color kReportBackground = Color::opaque(0, 0, 0);

EMBER_COLD_FN EMBER_PRINTF_FMT(1, 2) void append(const char* fmt, ...)
{
    const usize room = sizeof(s_report) - s_report_length;
    if (room <= 1)
    {
        return;
    }

    va_list args;
    va_start(args, fmt);
    const int written = std::vsnprintf(&s_report[s_report_length], room, fmt, args);
    va_end(args);

    if (written > 0)
    {
        const usize length = static_cast<usize>(written);
        s_report_length += length < room ? length : room - 1;
    }
}

// Every line of the report so far as a FATAL line, through every sink.
EMBER_COLD_FN void log_report()
{
    const char* line = s_report;
    const char* const end = s_report + s_report_length;
    while (line < end)
    {
        const char* line_end = line;
        while (line_end < end && *line_end != '\n')
        {
            ++line_end;
        }

        log::write_always(log::Level::Fatal, log::Channel::Core, "%.*s", static_cast<int>(line_end - line), line);
        line = line_end + 1;
    }
}

// The frames five to a line, for the screen's 64 columns.
EMBER_COLD_FN void append_frames(std::span<const usize> frames)
{
    if (frames.empty())
    {
        return;
    }

    append("Call stack, innermost first:\n");
    u32 index = 0;
    for (const usize frame : frames)
    {
        const bool line_ends = index % 5 == 4 || index + 1 == frames.size();
        append("0x%08x%s", frame, line_ends ? "\n" : " ");
        ++index;
    }
}

// Logs the frames and the end line, stops the main thread if another one is reporting, shows the
// report and sleeps. s_report holds what was already logged; the screen gets it again with the
// frames.
[[noreturn]] EMBER_COLD_FN void finish_report(std::span<const usize> frames)
{
    // The graphics path as the crash left it (EMBER_ENABLE_GPU_DUMP): read now, since the screen
    // resets VIF1, VU1 and the GIF.
    gpu::dump_for_crash();

    if (!frames.empty())
    {
        log_callstack(frames);
    }

    log::write_always(log::Level::Fatal, log::Channel::Core, "%s", kCrashReportEnd);

    // Main's next frame would draw over the report. Stopped only now, after the log, since main may
    // have held a lock the log needed.
    const sys::ThreadId self = sys::current_thread_id();
    if (s_main_thread != 0 && self != s_main_thread)
    {
        sys::suspend_thread(s_main_thread);
    }

    append_frames(frames);
    if (!frames.empty())
    {
        append("Resolve with ember-run, or addr2line -f -C -e <the ELF>\n");
    }

    screen::begin();
    screen::set_colors(kReportText, kReportBackground);
    screen::print("%s", s_report);

    sys::sleep_forever();
}

// ------------------------------------------------------------------------------------------------
// CPU exceptions

    #if EMBER_ENABLE_EXCEPTION_HANDLER

// MIPS ExcCode values libeedebug routes to level 1 handlers; syscall (8) and breakpoint (9) stay
// the kernel's and a debugger's.
EMBER_COLD_FN const char* cause_name(u32 cause)
{
    switch (cause)
    {
    case 1: return "TLB modified";
    case 2: return "TLB refill (load/fetch)";
    case 3: return "TLB refill (store)";
    case 4: return "Address error (load/fetch)";
    case 5: return "Address error (store)";
    case 6: return "Bus error (instruction fetch)";
    case 7: return "Bus error (data)";
    case 10: return "Reserved instruction";
    case 11: return "Coprocessor unusable";
    case 12: return "Arithmetic overflow";
    case 13: return "Trap";
    default: return "Unknown";
    }
}

// What the report needs, copied out of the frame: all the handler does at exception level.
struct Fault
{
    u32 cause;
    u32 epc;
    u32 bad_vaddr;
    u32 status;
    u32 ra;
    u32 sp;
    u32 fp;
    u32 gp;
    u32 a[4];
    u32 v[2];
};

// How far the report got. A fault inside report_exception re-enters the handler, which goes by it.
enum class Stage : u8
{
    Idle,      // no fault yet
    Reporting, // report_exception's first run
    Retrying,  // that faulted, most likely in the unwind: once more without it
    Stopped,   // the retry faulted too
};

static volatile Stage s_stage = Stage::Idle;
static Fault s_fault = {};

// report_exception runs on this, not on the faulting thread's stack, which may be what broke.
constexpr u32 kReportStackBytes = 16u * 1024u;
alignas(64) static u8 s_report_stack[kReportStackBytes];

// The low 32 bits of a saved 128-bit EE register, and a 32-bit write to one.
u32 reg(const u32 (&r)[4])
{
    return r[0];
}

void set_reg(u32 (&r)[4], u32 value)
{
    r[0] = value;
    r[1] = 0;
    r[2] = 0;
    r[3] = 0;
}

bool in_our_text(u32 address)
{
    return address >= reinterpret_cast<u32>(_ftext) && address < reinterpret_cast<u32>(_etext);
}

[[noreturn]] EMBER_COLD_FN void report_exception()
{
    // The fault may have struck with interrupts masked; the log and the screen need them.
    EIntr();

    const Fault& fault = s_fault;
    const sys::ThreadId thread = sys::current_thread_id();

    s_report_length = 0;
    append("EE CPU EXCEPTION: %s (cause %u), thread %llu%s\n", cause_name(fault.cause), fault.cause, thread - 1,
           thread == s_main_thread ? " (main)" : "");
    append("EPC 0x%08x  BadVAddr 0x%08x  Status 0x%08x\n", fault.epc, fault.bad_vaddr, fault.status);
    append("ra  0x%08x  sp 0x%08x  fp 0x%08x  gp 0x%08x\n", fault.ra, fault.sp, fault.fp, fault.gp);

    // A null pointer handed to a callee is the common shape of this fault; $a0-$a3 usually hold it.
    append("a0-a3 0x%08x 0x%08x 0x%08x 0x%08x\n", fault.a[0], fault.a[1], fault.a[2], fault.a[3]);
    append("v0-v1 0x%08x 0x%08x\n", fault.v[0], fault.v[1]);

    // Where to unwind from depends on where the fault landed. In our code EPC names the faulting
    // instruction and the walk goes back from it. Outside it (a kernel routine handed a bad
    // pointer) the prologues cannot be read, and $ra points back into the function of ours that
    // made the call. The first frame is the address the walk starts from.
    // In our code the faulting function may have no frame (a leaf, or a path before its frame
    // opens): walk_fault goes by $ra then.
    u32 walk_from = 0;
    bool from_fault = false;
    if (s_stage == Stage::Retrying)
    {
        append("Walking the stack faulted as well, so it is left out.\n");
    }
    else if (in_our_text(fault.epc))
    {
        walk_from = fault.epc;
        from_fault = true;
    }
    else if (in_our_text(fault.ra))
    {
        append("EPC is outside our code: a kernel or library call faulted.\n");
        walk_from = fault.ra - 8u;
    }
    else
    {
        append("EPC and $ra are both outside our code: a smashed stack,\n"
               "or a jump through a corrupt pointer.\n");
    }

    // Without the collector the report has the registers only.
    usize frames[kMaxCallstackFrames];
    u32 count = 0;
        #if EMBER_ENABLE_CALLSTACK
    if (walk_from != 0)
    {
        frames[0] = walk_from;
        const std::span<usize> callers{ frames + 1, kMaxCallstackFrames - 1 };
        count = 1 + (from_fault ? detail::walk_fault_callstack(walk_from, fault.sp, fault.ra, callers)
                                : detail::walk_callstack(walk_from, fault.sp, callers));
    }
        #else  // EMBER_ENABLE_CALLSTACK
    static_cast<void>(walk_from);
    static_cast<void>(from_fault);
        #endif // EMBER_ENABLE_CALLSTACK

    log_report();
    finish_report({ frames, count });
}

int on_exception(EE_RegFrame* frame)
{
    switch (s_stage)
    {
    case Stage::Idle:
        s_fault.cause = (frame->cause >> 2) & 0x1Fu;
        s_fault.epc = frame->epc;
        s_fault.bad_vaddr = frame->badvaddr;
        s_fault.status = frame->status;
        s_fault.ra = reg(frame->ra);
        s_fault.sp = reg(frame->sp);
        s_fault.fp = reg(frame->fp);
        s_fault.gp = reg(frame->gp);
        s_fault.a[0] = reg(frame->a0);
        s_fault.a[1] = reg(frame->a1);
        s_fault.a[2] = reg(frame->a2);
        s_fault.a[3] = reg(frame->a3);
        s_fault.v[0] = reg(frame->v0);
        s_fault.v[1] = reg(frame->v1);
        s_stage = Stage::Reporting;
        break;

    case Stage::Reporting:
        s_stage = Stage::Retrying; // s_fault keeps the first fault
        break;

    case Stage::Retrying:
    case Stage::Stopped:
        // Nothing is safe to try any more, and returning would resume the fault.
        s_stage = Stage::Stopped;
        for (;;)
        {
        }
    }

    // libeedebug reloads every register from the frame and erets to its EPC: the faulting thread
    // resumes in report_exception, on the report's stack.
    frame->epc = reinterpret_cast<u32>(&report_exception);
    set_reg(frame->sp, reinterpret_cast<u32>(s_report_stack + kReportStackBytes));
    set_reg(frame->ra, 0);
    return 0;
}

    #endif // EMBER_ENABLE_EXCEPTION_HANDLER

} // namespace

EMBER_COLD_FN void install_crash_handlers()
{
    s_main_thread = sys::current_thread_id();

    #if EMBER_ENABLE_EXCEPTION_HANDLER
    // Level 1 only: level 2 is the debug/counter vector of hardware breakpoints, which a real
    // debugger wants left alone.
    if (ee_dbg_install(1) < 0)
    {
        log::warning(log::Channel::Core, "crash: the EE exception handlers could not be installed");
        return;
    }

    // TLB refill (1-3), address and bus errors (4-7) and the instruction faults (10-13).
    for (int cause = 1; cause <= 13; ++cause)
    {
        if (cause != 8 && cause != 9)
        {
            ee_dbg_set_level1_handler(cause, on_exception);
        }
    }
    #endif // EMBER_ENABLE_EXCEPTION_HANDLER
}

namespace detail
{

[[noreturn]] EMBER_COLD_FN void report_fatal(const char* message, std::span<const usize> frames)
{
    if (s_fatal_reported)
    {
        sys::sleep_forever();
    }

    s_fatal_reported = true;

    // The message already has its FATAL line; the screen gets it under a heading.
    s_report_length = 0;
    append("FATAL ERROR\n%s\n", message);
    finish_report(frames);
}

} // namespace detail
} // namespace ember::debug

#endif // EMBER_ENABLE_EXCEPTION_HANDLER || EMBER_ENABLE_CALLSTACK || EMBER_ENABLE_DEBUG_SCREEN
