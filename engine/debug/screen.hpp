// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: screen.hpp
// Brief: The debug screen (core.md §2, D-51): EMBER_ENABLE_DEBUG_SCREEN, PS2 only. Text in an 8x8
//        font on a 64x22 grid, drawn without the renderer: begin() takes the GS over for good, so it
//        still works once the renderer has failed. The crash reports use it; a game may too, for a
//        last message (no data found, a missing disc), after which the renderer must not present.
//        With the switch off (Release off by default, and always on PC) the functions are empty inline
//        stubs, so callers need no #if.
//
//   debug::screen::begin();
//   debug::screen::set_colors(Color::opaque(255, 64, 64), Color::opaque(0, 0, 0));
//   debug::screen::print("No game data found.\nInsert the disc and restart.\n");
// ================================================================================================
#pragma once

#include "ember/engine/math/types.hpp"
#include "ember/engine/types.hpp"

namespace ember::debug::screen
{

constexpr u32 kColumns = 64;
constexpr u32 kRows = 22;

#if EMBER_ENABLE_DEBUG_SCREEN

// Resets every path into the GS (DMA, VIF1, VU1, GIF), sets the display up in the console's TV
// standard with a private frame buffer, and clears it. print() calls it first if nobody did.
EMBER_COLD_FN void begin();

// Prints at the cursor in the current colours, moving it; '\n' starts a line and '\t' moves to the
// next multiple of 4 columns. Past the last row it wraps to the first, clearing each line it reaches.
// Characters outside printable ASCII show as '?'. Nothing goes to the log: log what matters too.
EMBER_COLD_FN void print(const char* fmt, ...) EMBER_PRINTF_FMT(1, 2);

// The text colour for print() and the background behind each character; alpha is ignored. Default:
// white on black.
void set_colors(Color text, Color background);

// Moves the cursor (clamped to the grid).
void set_cursor(u32 column, u32 row);

// clear() also moves the cursor to (0, 0); clear_line() leaves it.
EMBER_COLD_FN void clear();
EMBER_COLD_FN void clear_line(u32 row);

#else // EMBER_ENABLE_DEBUG_SCREEN

EMBER_FORCEINLINE void begin() {}

EMBER_FORCEINLINE void print(const char* /*fmt*/, ...) EMBER_PRINTF_FMT(1, 2);
EMBER_FORCEINLINE void print(const char* /*fmt*/, ...) {}

EMBER_FORCEINLINE void set_colors(Color /*text*/, Color /*background*/) {}
EMBER_FORCEINLINE void set_cursor(u32 /*column*/, u32 /*row*/) {}

EMBER_FORCEINLINE void clear() {}
EMBER_FORCEINLINE void clear_line(u32 /*row*/) {}

#endif // EMBER_ENABLE_DEBUG_SCREEN

} // namespace ember::debug::screen
