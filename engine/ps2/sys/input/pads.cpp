// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: pads.cpp
// Brief: Pads on the PS2 (engine/sys/input/pads.hpp): libpad over the boot ROM's SIO2MAN and
//        PADMAN, both controller ports.
//
// Derived from quake2-ps2: src/ps2/input/pad.cpp (the port state machine, the motor alignment,
// stale reads) and iop_boot.cpp (closing a launcher's ports), for both ports at once. What the
// pads need (iop.md, ps2-platform.md):
//   - The ROM's PADMAN, the family the ROM's MCMAN/MCSERV belong to (ps2sdk's padman needs its
//     own SIO2MAN, which the ROM's card drivers do not link against). padInit binds its RPC in a
//     loop and never returns without PADMAN: it is started and found resident first.
//   - A launcher's PADMAN may still feed a port it opened into memory that is ours now: when one
//     was resident, both ports are closed before ours open.
//   - Each port DMAs its state into a 256-byte, 64-byte-aligned area that lives as long as the
//     port is open: static storage.
//   - Buttons read active low. padRead returning 0 is a poll with no fresh data, not a release:
//     the last state stands.
//   - The DualShock mode is locked (the pad's ANALOG button cannot switch it back), and the motors
//     take their alignment only after the mode is set, which resets it.
//   - Every padSetActDirect is a blocking RPC: motors are sent only when a value changes.
//   - libpad's RPC calls share one buffer with no lock: main thread only.
// ================================================================================================

#include "ember/engine/sys/input/pads.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/ps2/sys/iop/module_manager.hpp"
#include "ember/engine/sys/input/decode.hpp"

#include <libpad.h>

namespace ember::sys::input
{
namespace
{

constexpr const char* kPadServer = "padman"; // PADMAN's IRX name, the ROM's and a launcher's
constexpr int kSlot = 0;                     // no multitap
constexpr u32 kDmaBytes = 256;
constexpr u8 kMotorsUnknown = 0xFF;

// Byte 0 of a padSetActDirect drives the small motor, byte 1 the large one.
constexpr char kMotorAlign[6] = {
    0, 1, static_cast<char>(0xFF), static_cast<char>(0xFF), static_cast<char>(0xFF), static_cast<char>(0xFF)
};

enum class Phase : u8
{
    Closed,        // the port did not open
    Disconnected,  // waiting for a pad
    SettingMode,   // DualShock mode asked for
    SettingMotors, // motor alignment asked for
    Ready,
};

struct Port
{
    Phase phase = Phase::Closed;
    bool has_motors = false;
    u8 sent_small = kMotorsUnknown;
    u8 sent_large = kMotorsUnknown;
};

alignas(64) static u8 s_dma[kPadPorts][kDmaBytes];
static Port s_ports[kPadPorts];
static bool s_driver_up = false; // padInit once per run (PADMAN 1.x cannot init again after padEnd)
static bool s_in_use = false;

bool connected(int state)
{
    return state == PAD_STATE_STABLE || state == PAD_STATE_FINDCTP1;
}

bool request_done(int port)
{
    return padGetReqState(port, kSlot) != PAD_RSTAT_BUSY;
}

EMBER_COLD_FN bool start_driver()
{
    if (s_driver_up)
    {
        return true;
    }

    iop::ModuleManager& modules = iop::module_manager();
    const bool launcher_left_one = modules.is_resident(kPadServer);
    if (!modules.require(iop::ModuleId::Padman) || !modules.is_resident(kPadServer))
    {
        log::error(log::Channel::Input, "pads: the pad driver (rom0:PADMAN) did not start");
        return false;
    }

    if (padInit(0) != 1)
    {
        log::error(log::Channel::Input, "pads: padInit failed");
        return false;
    }

    if (launcher_left_one)
    {
        // Closing a port that is not open is harmless.
        padPortClose(0, kSlot);
        padPortClose(1, kSlot);
    }

    s_driver_up = true;
    return true;
}

void set_motors(int port, Port& state, u8 small_motor, u8 large_motor)
{
    if (!state.has_motors || (small_motor == state.sent_small && large_motor == state.sent_large))
    {
        return;
    }

    const char direct[6] = { static_cast<char>(small_motor), static_cast<char>(large_motor), 0, 0, 0, 0 };
    if (padSetActDirect(port, kSlot, direct) == 1)
    {
        state.sent_small = small_motor;
        state.sent_large = large_motor;
    }
}

} // namespace

EMBER_COLD_FN bool Pads::init(const PadsConfig& config)
{
    EMBER_VERIFY_MSG(!m_initialized && !s_in_use, "one Pads at a time");
    m_config = config;
    for (PadState& state : m_states)
    {
        state = PadState{};
    }

    if (!start_driver())
    {
        return false;
    }

    u32 open = 0;
    for (int port = 0; port < static_cast<int>(kPadPorts); ++port)
    {
        Port& state = s_ports[port];
        state = Port{};
        if (padPortOpen(port, kSlot, s_dma[port]) != 0)
        {
            state.phase = Phase::Disconnected;
            ++open;
        }
    }

    if (open == 0)
    {
        log::error(log::Channel::Input, "pads: neither controller port opened");
        return false;
    }

    s_in_use = true;
    m_initialized = true;
    log::info(log::Channel::Input, "pads: driver up, %u of %u ports open", open, kPadPorts);
    return true;
}

EMBER_COLD_FN void Pads::shutdown()
{
    if (!m_initialized)
    {
        return;
    }

    for (int port = 0; port < static_cast<int>(kPadPorts); ++port)
    {
        Port& state = s_ports[port];
        if (state.phase == Phase::Ready)
        {
            set_motors(port, state, 0, 0);
        }
        if (state.phase != Phase::Closed)
        {
            padPortClose(port, kSlot);
        }
        state = Port{};
    }

    for (PadState& pad : m_states)
    {
        pad = PadState{};
    }
    s_in_use = false;
    m_initialized = false;
}

void Pads::update()
{
    if (!m_initialized)
    {
        return;
    }

    for (int port = 0; port < static_cast<int>(kPadPorts); ++port)
    {
        Port& state = s_ports[port];
        PadState& pad = m_states[port];
        pad.pressed = 0;
        pad.released = 0;
        if (state.phase == Phase::Closed)
        {
            continue;
        }

        const int pad_state = padGetState(port, kSlot);
        if (pad_state == PAD_STATE_DISCONN && state.phase != Phase::Disconnected)
        {
            // Unplugged: everything held is released, and the next pad starts over.
            detail::release_all(pad);
            pad.connected = false;
            pad.analog = false;
            pad.rumble = false;
            state = Port{ Phase::Disconnected, false, kMotorsUnknown, kMotorsUnknown };
            log::info(log::Channel::Input, "pads: port %d: disconnected", port + 1);
            continue;
        }

        switch (state.phase)
        {
        case Phase::Disconnected:
            if (connected(pad_state))
            {
                if (padInfoMode(port, kSlot, PAD_MODETABLE, -1) > 0)
                {
                    padSetMainMode(port, kSlot, PAD_MMODE_DUALSHOCK, PAD_MMODE_LOCK);
                    state.phase = Phase::SettingMode;
                }
                else
                {
                    state.phase = Phase::Ready; // a digital pad: buttons only
                }
            }
            break;

        case Phase::SettingMode:
            if (connected(pad_state) && request_done(port))
            {
                const bool motors = padInfoAct(port, kSlot, -1, 0) > 0 && padSetActAlign(port, kSlot, kMotorAlign) == 1;
                state.phase = motors ? Phase::SettingMotors : Phase::Ready;
            }
            break;

        case Phase::SettingMotors:
            if (connected(pad_state) && request_done(port))
            {
                state.has_motors = padGetReqState(port, kSlot) == PAD_RSTAT_COMPLETE;
                state.sent_small = kMotorsUnknown;
                state.sent_large = kMotorsUnknown;
                state.phase = Phase::Ready;
            }
            break;

        case Phase::Ready:
        {
            padButtonStatus data;
            if (padRead(port, kSlot, &data) == 0)
            {
                break; // no fresh data: the last state stands
            }

            if (!pad.connected)
            {
                pad.connected = true;
                pad.rumble = state.has_motors;
                log::info(log::Channel::Input, "pads: port %d: connected (type %u%s)", port + 1,
                          static_cast<u32>(data.mode >> 4), state.has_motors ? ", motors" : "");
            }

            detail::apply_buttons(pad, detail::decode_ps2_buttons(data.btns));
            const u32 type = static_cast<u32>(data.mode >> 4);
            pad.analog = type == PAD_TYPE_ANALOG || type == PAD_TYPE_DUALSHOCK;
            if (pad.analog)
            {
                detail::set_sticks(
                    pad, detail::decode_ps2_axis(data.ljoy_h, 0.0f), detail::decode_ps2_axis(data.ljoy_v, 0.0f),
                    detail::decode_ps2_axis(data.rjoy_h, 0.0f), detail::decode_ps2_axis(data.rjoy_v, 0.0f), m_config);
            }
            break;
        }

        case Phase::Closed: break;
        }
    }
}

void Pads::set_rumble(PadPort port, bool small_motor, u8 large_motor)
{
    if (!m_initialized)
    {
        return;
    }

    Port& state = s_ports[pad_index(port)];
    if (state.phase == Phase::Ready)
    {
        set_motors(static_cast<int>(pad_index(port)), state, small_motor ? 1 : 0, large_motor);
    }
}

} // namespace ember::sys::input
