// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: input.hpp
// Brief: Input (system.md §5): game pads in both controller ports and a USB keyboard, each an
//        object the game creates only if it wants it. Nothing in the engine touches them, so a
//        game without input loads no IOP driver and links no input code.
//
//   input::Pads pads;          pads.init();        // Game::init
//   input::Keyboard keyboard;  keyboard.init();    // Game::init; PS2: IRX_MODULES ps2kbd
//   pads.update(); keyboard.update(loader.busy()); // each Game::update, then read their state
// ================================================================================================
#pragma once

#include "ember/engine/sys/input/keyboard.hpp"
#include "ember/engine/sys/input/keys.hpp"
#include "ember/engine/sys/input/pads.hpp"
