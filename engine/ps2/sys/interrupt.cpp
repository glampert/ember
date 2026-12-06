// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: interrupt.cpp
// Brief: PS2 INTC handlers and T2 timer alarms (engine/ps2/sys/interrupt.hpp).
//
// - INTC handlers end with ExitHandler() (`sync; ei`, a kernel bug workaround ps2sdk requires
//   before every handler returns). Their return value lets the line's later handlers run; the
//   InterruptHandler test installs two on VBLANK_S and checks that both fire.
// - A line stays enabled only while it has a handler. Enabled with none, the line is never
//   acknowledged and the kernel re-enters for it forever: in PCSX2 the program froze right after
//   the last VBLANK_S handler was removed. The handlers here are the engine's only INTC handlers
//   (ember-lint's thread-api rule), so a count per line knows when the last one goes.
// - Timer alarm callbacks run inside ps2sdk's own INTC_TIM2 handler, which already ends with
//   ExitHandler(): calling it in the callback would re-enable interrupts in the middle of that
//   handler's alarm list walk. A callback returns the ticks to its next run, or 0: ps2sdk then
//   frees the alarm, and its id may come back for another alarm, so stop() releases only an
//   alarm that has not fired (checked with interrupts off, so it cannot fire in between).
// ================================================================================================

#include "ember/engine/ps2/sys/interrupt.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"

#include <kernel.h>
#include <timer_alarm.h>

namespace ember::sys::ps2
{

static_assert(static_cast<s32>(Intc::Gs) == INTC_GS && static_cast<s32>(Intc::VblankStart) == INTC_VBLANK_S &&
                  static_cast<s32>(Intc::VblankEnd) == INTC_VBLANK_E && static_cast<s32>(Intc::Vif1) == INTC_VIF1 &&
                  static_cast<s32>(Intc::Vu1) == INTC_VU1 && static_cast<s32>(Intc::Ipu) == INTC_IPU &&
                  static_cast<s32>(Intc::Timer0) == INTC_TIM0 && static_cast<s32>(Intc::Timer1) == INTC_TIM1,
              "Intc matches kernel.h");

namespace
{

// What an INTC handler returns so the kernel goes on to the line's next handler.
constexpr s32 kContinueChain = 0;

// Installed handlers per INTC line; changed with interrupts off.
constexpr s32 kIntcLines = 16;
static u32 s_handlers_on_line[kIntcLines] = {};

// Interrupts off for a short critical section; restores the previous state.
class InterruptsOff final
{
public:
    InterruptsOff()
        : m_were_enabled{ DIntr() != 0 }
    {
    }

    ~InterruptsOff()
    {
        if (m_were_enabled)
        {
            EIntr();
        }
    }

    InterruptsOff(const InterruptsOff&) = delete;
    InterruptsOff& operator=(const InterruptsOff&) = delete;

private:
    const bool m_were_enabled;
};

} // namespace

// ------------------------------------------------------------------------------------------------
// InterruptHandler

bool InterruptHandler::install_erased(Intc intc, sys::detail::Invoker invoker, sys::detail::ErasedFn handler,
                                      void* user)
{
    EMBER_ASSERT_MSG(!installed(), "InterruptHandler: already installed on cause %d", m_cause);

    const s32 cause = static_cast<s32>(intc);
    EMBER_ASSERT(cause >= 0 && cause < kIntcLines);

    // Everything dispatch() reads is set before the handler can run.
    m_invoker = invoker;
    m_handler = handler;
    m_user = user;
    m_cause = cause;

    const InterruptsOff interrupts_off;
    const s32 id = AddIntcHandler2(cause, &InterruptHandler::dispatch, -1, this); // after the others
    if (id < 0)
    {
        m_cause = -1;
        return false;
    }

    m_handler_id = id;
    if (s_handlers_on_line[cause]++ == 0)
    {
        EnableIntc(cause);
    }
    return true;
}

void InterruptHandler::uninstall()
{
    if (!installed())
    {
        return;
    }

    const InterruptsOff interrupts_off;
    if (--s_handlers_on_line[m_cause] == 0)
    {
        DisableIntc(m_cause);
    }

    RemoveIntcHandler(m_cause, m_handler_id);
    m_handler_id = -1;
    m_cause = -1;
}

s32 InterruptHandler::dispatch(s32 /*cause*/, void* self, void* /*address*/)
{
    const InterruptHandler* handler = static_cast<const InterruptHandler*>(self);
    handler->m_invoker(handler->m_handler, handler->m_user);
    ExitHandler();
    return kContinueChain;
}

// ------------------------------------------------------------------------------------------------
// Alarm

bool Alarm::start_erased(u64 ticks, sys::detail::Invoker invoker, sys::detail::ErasedFn callback, void* user,
                         bool periodic)
{
    EMBER_ASSERT_MSG(m_alarm_id < 0, "Alarm: started twice");
    EMBER_ASSERT(ticks > 0);

    m_invoker = invoker;
    m_callback = callback;
    m_user = user;
    m_period = ticks;
    m_periodic = periodic;
    m_fired = false;

    const s32 id = SetTimerAlarm(ticks, &Alarm::dispatch, this);
    if (id < 0)
    {
        log::error(log::Channel::Sys, "Alarm: SetTimerAlarm failed (0x%08x)", static_cast<u32>(id));
        return false;
    }

    m_alarm_id = id;
    return true;
}

void Alarm::stop()
{
    if (m_alarm_id < 0)
    {
        return;
    }

    const InterruptsOff interrupts_off;
    if (m_periodic || !m_fired)
    {
        [[maybe_unused]] const s32 result = ReleaseTimerAlarm(m_alarm_id);
        EMBER_ASSERT_MSG(result >= 0, "Alarm: ReleaseTimerAlarm failed (0x%08x)", static_cast<u32>(result));
    }
    m_alarm_id = -1;
}

u64 Alarm::dispatch(s32 /*alarm_id*/, u64 /*scheduled*/, u64 /*actual*/, void* self, void* /*pc*/)
{
    Alarm* alarm = static_cast<Alarm*>(self);
    alarm->m_invoker(alarm->m_callback, alarm->m_user);
    alarm->m_fired = true;
    return alarm->m_periodic ? alarm->m_period : 0;
}

} // namespace ember::sys::ps2
