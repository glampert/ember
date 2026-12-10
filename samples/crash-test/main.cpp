// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: crash-test: the crash reports (engine/debug/crash.hpp, D-51). It draws a few frames, so
//        the renderer is mid-flight when the report takes the GS over, then on frame 30 does what
//        --crash says:
//          trap     a trap instruction three calls deep (crash_test_level_1/2/3)
//          smashed  $sp zeroed, then the trap: the unwind must stop cleanly
//          thread   the trap on a worker thread: main stops, the report names the worker
//          fatal    fatal_error() three calls deep
//          verify   a failed EMBER_VERIFY
//          assert   a failed EMBER_ASSERT (Debug; elsewhere it logs that asserts are off)
//          screen   the debug screen's test page (every glyph, colours), then waits
//          gif-stall  a GIF packet short of its data on PATH2: the renderer's next wait stalls
//          vu-stall   a VU1 microprogram that never ends: the same
//        Without --crash it runs on (--frames N ends it). The exception kinds are PS2 only: PCSX2
//        skips a null access with a TLB Miss line instead of raising an exception, so the trap
//        (teq $zero, $zero) is what reaches the handler. On PC they trap through the compiler, and
//        `screen` and the stalls do nothing. The stalls need EMBER_ENABLE_GPU_DUMP (D-52): the
//        renderer then gives up after a second and dumps the graphics path.
//
//   ember-run run build/ps2-debug/bin/crash-test.elf -- --crash trap
// ================================================================================================

#include "ember/engine/assert.hpp"
#include "ember/engine/debug/gpu.hpp"
#include "ember/engine/debug/screen.hpp"
#include "ember/engine/game/game.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/sys/cmdline.hpp"
#include "ember/engine/sys/thread.hpp"

#include <cstring>

using namespace ember;

namespace
{

enum class Kind : u8
{
    None,
    Trap,
    Smashed,
    Thread,
    Fatal,
    Verify,
    Assert,
    Screen,
    GifStall,
    VuStall,
};

constexpr u32 kCrashFrame = 30;

// Kept from the optimizer: the checks below must not fold away.
static volatile u32 s_zero = 0;

Kind parse_kind(const char* name)
{
    struct Entry
    {
        const char* name;
        Kind kind;
    };
    constexpr Entry kKinds[] = {
        { "trap", Kind::Trap },     { "smashed", Kind::Smashed },    { "thread", Kind::Thread },
        { "fatal", Kind::Fatal },   { "verify", Kind::Verify },      { "assert", Kind::Assert },
        { "screen", Kind::Screen }, { "gif-stall", Kind::GifStall }, { "vu-stall", Kind::VuStall },
    };

    if (name == nullptr)
    {
        return Kind::None;
    }

    for (const Entry& entry : kKinds)
    {
        if (std::strcmp(entry.name, name) == 0)
        {
            return entry.kind;
        }
    }

    fatal_error("crash-test: unknown --crash %s (trap, smashed, thread, fatal, verify, assert, screen, "
                "gif-stall, vu-stall)",
                name);
}

void trap()
{
#if EMBER_PLATFORM_PS2
    asm volatile("teq $zero, $zero");
#else
    __builtin_trap();
#endif
}

// noipa: each stays a real function with a real call, so the report names all three.
EMBER_NOIPA void crash_test_level_3(Kind kind)
{
    switch (kind)
    {
    case Kind::Fatal: fatal_error("crash-test: fatal_error three calls deep (value %u)", s_zero);
    case Kind::Smashed:
#if EMBER_PLATFORM_PS2
        asm volatile("move $sp, $zero \n\t"
                     "teq  $zero, $zero");
#endif
        trap();
        break;
    default: trap(); break;
    }
}

EMBER_NOIPA void crash_test_level_2(Kind kind)
{
    crash_test_level_3(kind);
    s_zero = 0;
}

EMBER_NOIPA void crash_test_level_1(Kind kind)
{
    crash_test_level_2(kind);
    s_zero = 0;
}

// The worker for --crash thread: below main, so it runs while main waits for the vsync.
struct Worker
{
    Kind kind = Kind::Trap;
};

void worker_entry(Worker& worker)
{
    crash_test_level_1(worker.kind);
}

alignas(16) static u8 s_worker_stack[16 * 1024];
static Worker s_worker;
static sys::Thread s_worker_thread;

void show_test_page()
{
    debug::screen::begin();
    debug::screen::set_colors(Color::opaque(255, 255, 255), Color::opaque(0, 0, 0));
    debug::screen::print("crash-test: the debug screen's test page\n\n");

    for (u32 code = 0x20; code < 0x7F; ++code)
    {
        debug::screen::print("%c", static_cast<char>(code));
        if ((code - 0x20) % 32 == 31)
        {
            debug::screen::print("\n");
        }
    }

    debug::screen::print("\n\n");
    debug::screen::set_colors(Color::opaque(255, 64, 64), Color::opaque(0, 0, 0));
    debug::screen::print("red text on black (the crash report's colours)\n");
    debug::screen::set_colors(Color::opaque(0, 0, 0), Color::opaque(255, 255, 0));
    debug::screen::print("black on yellow\n");
    debug::screen::set_colors(Color::opaque(255, 255, 255), Color::opaque(0, 0, 160));
    debug::screen::print("tab:\tstop\tstop\n");

    debug::screen::set_colors(Color::opaque(128, 255, 128), Color::opaque(0, 0, 0));
    debug::screen::set_cursor(0, debug::screen::kRows - 1);
    debug::screen::print("the last row; close PCSX2 to end");
}

} // namespace

class CrashTest final : public game::Game
{
public:
    game::Config config() const override
    {
        game::Config config;
        config.title = "Ember: crash-test";
        config.user_folder = "crash-test";
        return config;
    }

    bool init() override
    {
        m_kind = parse_kind(sys::cmdline::flag_value("--crash"));
        log::info(log::Channel::Game, "crash-test: --crash %s on frame %u",
                  sys::cmdline::flag_value("--crash") != nullptr ? sys::cmdline::flag_value("--crash") : "(none)",
                  kCrashFrame);
        return true;
    }

    void update(const game::FrameInfo& frame) override
    {
        m_frame = frame.index;
        if (m_frame != kCrashFrame || m_kind == Kind::None)
        {
            return;
        }

        switch (m_kind)
        {
        case Kind::Trap:
        case Kind::Smashed:
        case Kind::Fatal: crash_test_level_1(m_kind); break;

        case Kind::Thread:
        {
            s_worker.kind = Kind::Trap;
            const sys::ThreadDesc<Worker> desc{ "crash-test worker", &worker_entry, s_worker, s_worker_stack,
                                                sys::ThreadPriority::Loader };
            EMBER_VERIFY(s_worker_thread.start(desc));
            log::info(log::Channel::Game, "crash-test: worker started");
            break;
        }

        case Kind::Verify: EMBER_VERIFY_MSG(s_zero == 1, "crash-test: a failed verify (%u)", s_zero); break;

        case Kind::Assert:
            EMBER_ASSERT_MSG(s_zero == 1, "crash-test: a failed assert (%u)", s_zero);
            log::info(log::Channel::Game, "crash-test: asserts are off in this build; running on");
            break;

        case Kind::Screen:
            log::info(log::Channel::Game, "crash-test: the debug screen's test page is up; close PCSX2 to end");
            show_test_page();
            sys::sleep_forever();

        case Kind::GifStall:
        case Kind::VuStall:
            debug::gpu::inject_fault(m_kind == Kind::GifStall ? debug::gpu::Fault::GifPacketOpen
                                                              : debug::gpu::Fault::Vu1Loop);
            log::info(log::Channel::Game, "crash-test: a broken packet goes out with this frame%s",
                      EMBER_ENABLE_GPU_DUMP ? "" : " (not in this build: no EMBER_ENABLE_GPU_DUMP)");
            break;

        case Kind::None: break;
        }
    }

    void render(renderer::Renderer& renderer) override
    {
        // A pulse, so a frozen picture is obvious, and triangles so the renderer has work queued.
        const u32 phase = m_frame % 60;
        renderer.set_clear_color(Color::opaque(0x20, static_cast<u8>(0x20 + phase), 0x40));

        const renderer::CanvasVertex triangle[] = {
            { Vec2{ 320.0f, 80.0f }, Color::opaque(255, 128, 0) },
            { Vec2{ 520.0f, 360.0f }, Color::opaque(255, 0, 128) },
            { Vec2{ 120.0f, 360.0f }, Color::opaque(128, 0, 255) },
        };
        renderer.canvas().triangles(triangle);
    }

private:
    Kind m_kind = Kind::None;
    u32 m_frame = 0;
};

EMBER_IMPL_GAME_MAIN(CrashTest)
