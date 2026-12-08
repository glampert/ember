// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: keyboard.cpp
// Brief: The USB keyboard on the PS2 (engine/sys/input/keyboard.hpp): libkbd over ps2kbd and usbd,
//        raw key codes (USB HID usages), never blocking.
//
// Derived from quake2-ps2: src/ps2/input/keyboard.cpp (the driver bring-up, raw non-blocking
// reads, the poll rate and the loader back-off) and iop_boot.cpp (usbd shared with USB storage,
// no keyboard on a disc boot). What the keyboard needs (iop.md, system.md §5):
//   - ps2kbd imports usbd: usbd starts first, or is already running for USB mass storage.
//   - A disc boot from a USB loader (OPL) runs the loader's own usbd, which a second would collide
//     with: no keyboard on Disc boots.
//   - libkbd reads the "usbkbd:dev" device file: every poll is a file read on the IOP, which
//     waits behind a background loader read. On a console that stalled a frame by about 300 ms,
//     every 640 ms. Polls skip while the loader reads, and are rare while the keyboard is idle.
//   - Raw mode reports every press and release as a HID usage, modifiers as 0xE0..0xE7; the driver
//     does not auto-repeat in raw mode.
// ================================================================================================

#include "ember/engine/sys/input/keyboard.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/ps2/sys/iop/module_manager.hpp"
#include "ember/engine/sys/boot.hpp"
#include "ember/engine/time/time.hpp"

#include <libkbd.h>

namespace ember::sys::input
{
namespace
{

constexpr u32 kActiveMs = 10'000; // keys in use: poll every update for this long after one
constexpr u32 kIdlePollMs = 250;  // otherwise
constexpr u32 kMaxReadsPerPoll = 64;

static bool s_driver_up = false; // once per run: the IOP modules must not start twice
static bool s_in_use = false;

EMBER_COLD_FN bool start_driver()
{
    if (s_driver_up)
    {
        return true;
    }

    if (boot_profile() == BootProfile::Disc)
    {
        log::warning(log::Channel::Input, "keyboard: not on a disc boot (a USB loader's usbd may be running)");
        return false;
    }

    iop::ModuleManager& modules = iop::module_manager();
    if (!modules.require(iop::ModuleId::Usbd) || !modules.require(iop::ModuleId::Ps2kbd))
    {
        log::warning(log::Channel::Input,
                     "keyboard: the driver did not start (embed it with IRX_MODULES ps2kbd and init the keyboard "
                     "in Game::init)");
        return false;
    }

    if (PS2KbdInit() == 0)
    {
        log::error(log::Channel::Input, "keyboard: PS2KbdInit failed");
        return false;
    }

    PS2KbdSetReadmode(PS2KBD_READMODE_RAW);
    PS2KbdSetBlockingMode(PS2KBD_NONBLOCKING);
    PS2KbdFlushBuffer();
    s_driver_up = true;
    return true;
}

} // namespace

EMBER_COLD_FN bool Keyboard::init()
{
    EMBER_VERIFY_MSG(!m_initialized && !s_in_use, "one Keyboard at a time");
    m_event_count = 0;
    for (u32& word : m_held)
    {
        word = 0;
    }

    if (!start_driver())
    {
        return false;
    }

    m_last_poll = 0;
    m_last_key = 0;
    s_in_use = true;
    m_initialized = true;
    log::info(log::Channel::Input, "keyboard: driver up (raw keys; a keyboard may be plugged in any time)");
    return true;
}

EMBER_COLD_FN void Keyboard::shutdown()
{
    if (!m_initialized)
    {
        return;
    }

    // The driver stays up for the run (its modules cannot start again); the next Keyboard reuses it.
    PS2KbdFlushBuffer();
    m_event_count = 0;
    for (u32& word : m_held)
    {
        word = 0;
    }
    s_in_use = false;
    m_initialized = false;
}

void Keyboard::update(bool loader_busy)
{
    m_event_count = 0;
    if (!m_initialized)
    {
        return;
    }

    const u64 now = time::now();
    bool any_held = false;
    for (const u32 word : m_held)
    {
        any_held = any_held || word != 0;
    }

    const bool active = any_held || (m_last_key != 0 && now - m_last_key < time::ms_to_ticks(kActiveMs));
    if (!active && m_last_poll != 0 && now - m_last_poll < time::ms_to_ticks(kIdlePollMs))
    {
        return;
    }

    // The read would wait behind the loader's: the next update tries again.
    if (loader_busy)
    {
        return;
    }

    m_last_poll = now;
    for (u32 read = 0; read < kMaxReadsPerPoll; ++read)
    {
        PS2KbdRawKey raw;
        if (PS2KbdReadRaw(&raw) <= 0)
        {
            break;
        }

        push(static_cast<Key>(raw.key), raw.state == PS2KBD_RAWKEY_DOWN);
        m_last_key = now;
    }
}

} // namespace ember::sys::input
