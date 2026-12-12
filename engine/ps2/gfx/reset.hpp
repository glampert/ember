// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: reset.hpp
// Brief: Resets of the paths into the GS (PS2 only), shared by gs::Device and the debug screen.
//        Stateless, so they are safe on fatal paths.
// ================================================================================================
#pragma once

namespace ember::gfx
{

// Frees every path into the GS, in libgs's GsResetPath order (ee/libgs/src/ResetPath.s): the DMA
// channels into VIF1 and the GIF (stopped under a DMAC suspend), VIF1, VU1 (when the thread has
// COP2), then the GIF. Otherwise a wedged pipeline leaves the GIF held and the next wait spins
// (ps2-platform.md, fatal paths; only a console shows it).
void reset_paths();

// Resets channel 2 and the DMAC's global registers so the GIF can be driven by hand whatever state
// the renderer left them in (Sony's DMAC init). The SIF channels' status and masks are kept.
void reset_gif_channel();

} // namespace ember::gfx
