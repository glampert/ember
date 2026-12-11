// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: keyboard.hpp
// Brief: A USB keyboard (system.md §5): key down and up events by physical key (keys.hpp) and the
//        keys held. PS2: ps2kbd in raw mode over usbd (engine/ps2/sys/input/keyboard.cpp). PC:
//        the window's keys through glfw (engine/pc/sys/input/keyboard.cpp).
//
// Opt-in, twice over on the PS2: the game embeds the driver (IRX_MODULES ps2kbd in its CMake) and
// calls Keyboard::init in Game::init, before the boot data with the embedded modules is released.
// A game that does neither loads and links nothing for it. One Keyboard at a time; main thread.
// No key repeat and no characters: text entry maps keys itself.
// ================================================================================================
#pragma once

#include "ember/engine/sys/input/keys.hpp"

#include <span>

namespace ember::sys::input
{

constexpr u32 kMaxKeyEvents = 32; // per update; more are dropped (a held key's up still arrives)

class Keyboard final
{
public:
    Keyboard() = default;
    ~Keyboard() { shutdown(); }

    Keyboard(const Keyboard&) = delete;
    Keyboard& operator=(const Keyboard&) = delete;

    // PS2: starts usbd (shared with USB mass storage) and the embedded ps2kbd, in Game::init.
    // False without the embedded module, on a disc boot (a USB loader such as OPL runs its own
    // usbd), or when the driver does not answer. True does not mean a keyboard is plugged in:
    // the driver cannot tell; keys simply arrive once one is.
    bool init();
    void shutdown();
    bool initialized() const { return m_initialized; }

    // Once a frame. loader_busy: a background read or write is in flight
    // (fs::loaders_busy() || sys::background_writer_busy(), as InputReplay passes). On the PS2 each
    // poll is a file read on the IOP, which waits behind the loader's (a frame stalled by about
    // 300 ms on a console): a busy loader skips the poll until the next update. Polls
    // every update while keys are in use (one held, or one pressed in the last 10 s), else every
    // 250 ms.
    void update(bool loader_busy = false);

    std::span<const KeyEvent> events() const { return { m_events, m_event_count }; } // this update's
    bool is_held(Key key) const { return (m_held[key_usage(key) / 32] & (1u << (key_usage(key) % 32))) != 0; }
    bool was_pressed(Key key) const;

    // Input playback (replay.hpp): this update's events replaced by recorded ones, instead of an
    // update; the held set follows them.
    void replace_events(std::span<const KeyEvent> events);

private:
    void push(Key key, bool down); // records the event and the held set

    KeyEvent m_events[kMaxKeyEvents];
    u32 m_event_count = 0;
    u32 m_held[kKeyCount / 32] = {};
    u64 m_last_poll = 0;
    u64 m_last_key = 0;
    bool m_initialized = false;
};

} // namespace ember::sys::input
