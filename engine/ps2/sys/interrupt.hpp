// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: interrupt.hpp
// Brief: PS2 only: INTC interrupt handlers and T2 timer alarms (system.md §1, D-44).
//
// Handlers and alarm callbacks run in interrupt context: they may only make the kernel's i* calls
// (Semaphore::signal_from_interrupt), never wait, log, allocate or touch the FPU state of the
// interrupted thread's work in progress. The trampolines here do the kernel's bookkeeping
// (ExitHandler() for INTC handlers), so callbacks never do.
// ================================================================================================
#pragma once

#include "ember/engine/sys/thread.hpp"
#include "ember/engine/types.hpp"

#if !EMBER_PLATFORM_PS2
    #error "engine/ps2/sys/interrupt.hpp is PS2 only"
#endif // !EMBER_PLATFORM_PS2

namespace ember::sys::ps2
{

// The INTC lines (kernel.h's INTC_* causes), so callers need no kernel header. ps2sdk owns Timer2
// (its system time and alarms) and the kernel Timer3.
enum class Intc : s32
{
    Gs = 0,
    Sbus = 1,
    VblankStart = 2,
    VblankEnd = 3,
    Vif0 = 4,
    Vif1 = 5,
    Vu0 = 6,
    Vu1 = 7,
    Ipu = 8,
    Timer0 = 9,
    Timer1 = 10,
};

// One handler on an INTC line. install() adds it after the line's other handlers and enables the
// line; uninstall() removes it and disables the line when it was the last (an enabled line with
// no handler is never acknowledged, and the kernel re-enters for it forever). Pinned.
class InterruptHandler final
{
public:
    constexpr InterruptHandler() = default;
    ~InterruptHandler() { uninstall(); }

    InterruptHandler(const InterruptHandler&) = delete;
    InterruptHandler& operator=(const InterruptHandler&) = delete;

    template<typename T>
    bool install(Intc cause, void (*handler)(T& user), T& user)
    {
        return install_erased(cause, &sys::detail::invoke_typed<T>, reinterpret_cast<sys::detail::ErasedFn>(handler),
                              sys::detail::erase_user(user));
    }

    void uninstall();
    bool installed() const { return m_handler_id >= 0; }

private:
    bool install_erased(Intc cause, sys::detail::Invoker invoker, sys::detail::ErasedFn handler, void* user);
    static s32 dispatch(s32 cause, void* self, void* address);

    sys::detail::Invoker m_invoker = nullptr;
    sys::detail::ErasedFn m_handler = nullptr;
    void* m_user = nullptr;
    s32 m_cause = -1;
    s32 m_handler_id = -1;
};

// A callback after `ticks` of time::now() (T2 bus clock: time::kTicksPerSecond per second), once
// or every `ticks`. ps2sdk's timer alarms run on T2; the kernel's own SetAlarm counts H-sync lines
// in a u16 and its ReleaseAlarm is broken on retail kernels. The shortest period is 0x3999 ticks
// (about 100 us): ps2sdk raises shorter ones to it. Pinned.
class Alarm final
{
public:
    constexpr Alarm() = default;
    ~Alarm() { stop(); }

    Alarm(const Alarm&) = delete;
    Alarm& operator=(const Alarm&) = delete;

    template<typename T>
    bool start(u64 ticks, void (*callback)(T& user), T& user, bool periodic)
    {
        return start_erased(ticks, &sys::detail::invoke_typed<T>, reinterpret_cast<sys::detail::ErasedFn>(callback),
                            sys::detail::erase_user(user), periodic);
    }

    // Cancels a pending alarm and releases it. Not from the alarm's own callback.
    void stop();

    // Started and still due to fire: periodic until stop(), one-shot until it has fired.
    bool active() const { return m_alarm_id >= 0 && (m_periodic || !m_fired); }

private:
    bool start_erased(u64 ticks, sys::detail::Invoker invoker, sys::detail::ErasedFn callback, void* user,
                      bool periodic);
    static u64 dispatch(s32 alarm_id, u64 scheduled, u64 actual, void* self, void* pc);

    sys::detail::Invoker m_invoker = nullptr;
    sys::detail::ErasedFn m_callback = nullptr;
    void* m_user = nullptr;
    u64 m_period = 0;
    s32 m_alarm_id = -1;
    bool m_periodic = false;
    volatile bool m_fired = false;
};

} // namespace ember::sys::ps2
