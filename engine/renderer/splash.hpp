// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: splash.hpp
// Brief: The boot splash image (D-56): a fixed-size 8-bit palette picture baked at build time by
//        `ember-tex splash` (tools/crates/ember-tex, run by cmake/EmberSplash.cmake's
//        ember_add_splash_image) into a source file that defines it.
//
//   // CMakeLists.txt: ember_add_splash_image(my-game NAME MyGame IMAGE art/splash.png)
//   #include "splash/my_game.splash.hpp"            // declares ember::splash::kMyGame
//   config.splash = &ember::splash::kMyGame;         // game::Config
//
// The PS2 shows it from Renderer::init, before the IOP boots, until the first frame presents: a
// PSMT8 texture and its CLUT uploaded to texture VRAM, drawn point-sampled and centred over the
// background colour. The PC draws the same data the same way (D-57): an R8_UINT index image and
// the CLUT, un-swizzled from CSM1, read through a palette shader, at a whole multiple of 1:1.
// ================================================================================================
#pragma once

#include "ember/engine/math/types.hpp"
#include "ember/engine/types.hpp"

namespace ember::renderer
{

// Every splash is this size: the script fits the source image into it, keeping its aspect.
constexpr u32 kSplashWidth = 512;
constexpr u32 kSplashHeight = 192;

struct SplashImage
{
    const u8* indices;  // kSplashWidth * kSplashHeight palette indices, rows top-down, 64-byte aligned
    const u32* palette; // 256 GS colours (R in the low byte, alpha 0x80), CSM1 order, 64-byte aligned
    Color background;   // what the rest of the screen is cleared to
};

} // namespace ember::renderer
