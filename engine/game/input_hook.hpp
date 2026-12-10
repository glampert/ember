// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: input_hook.hpp
// Brief: How game::run drives a game's input (game.md, D-53): a virtual interface whose default
//        does nothing. A game with input returns its sys::input::InputReplay (which updates the
//        devices, records and plays them back) from Game::input_hook(); run then calls it around
//        every Game::update. run only calls through this interface, so a game without input links
//        no input code (D-50).
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::game
{

class InputHook
{
public:
    InputHook() = default;
    virtual ~InputHook() = default;

    InputHook(const InputHook&) = delete;
    InputHook& operator=(const InputHook&) = delete;

    // After Game::init: reads --record-input, --play-input and --synthetic-input. False ends the
    // run with exit code 1 (a recording that would not open).
    virtual bool start() { return true; }

    // Before Game::update: the devices updated, then recorded, or the frame played back instead.
    // False when a playback has run out: run ends the loop.
    virtual bool begin_frame(u32 /*frame*/) { return true; }

    // After Game::update: the frame recorded with the game's state hash, or the hash checked
    // against the recording's. 0 is no hash (Game::state_hash's default).
    virtual void end_frame(u32 /*frame*/, u64 /*state_hash*/) {}

    // After the last frame: a recording written, a playback reported. The run's exit code when
    // nothing else failed: 1 for a recording that could not be written or a hash that differed.
    virtual int stop() { return 0; }
};

} // namespace ember::game
