// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: device.hpp
// Brief: gfx::gs::Device (PS2 only, rendering.md §1.1): the display mode, the VRAM layout, the
//        drawing environment, vsync and present, and VRAM capture.
//
//   gs::Device device;
//   device.init(mode);                       // output on, every buffer cleared, vsync handler up
//   ... per frame:
//   device.begin_frame();                    // a pipelined flip applied
//   gs::GifWriter writer{ packet };
//   device.write_frame_state(writer, gs::Target::Draw);
//   device.write_clear(writer, color);
//   ... draw, wait for the GS's FINISH ...
//   device.present(gs::PresentMode::Immediate);
//
// Present: two buffers flip at the next vsync of either field (32/32, 16/16); 32/16 copies its one
// PSMCT32 draw buffer into the PSMCT16S display buffer after the vsync, as dithered 64-pixel
// column sprites on PATH3. A pipelined present flips from the VBLANK handler and returns at once;
// begin_frame then waits for the flip before anything draws into the old front buffer. The 32/16
// copy needs a DMA kick, never made from the handler, so 32/16 presents as Immediate in both modes.
//
// The device owns the GS's IMR while it runs (every GS event masked: waits poll CSR) and restores
// the mask it found. Ported from doom3-bfg-ps2: src/ps2/renderer/gs.cpp (the layout, the 32/16
// copy, the vsync wait) and capture.cpp (the readback), with quake2-ps2's 480p DISPLAY
// (docs/reuse.md).
// ================================================================================================
#pragma once

#include "ember/engine/math/types.hpp"
#include "ember/engine/ps2/gfx/gs/display_mode.hpp"
#include "ember/engine/ps2/gfx/gs/gif.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::gfx::gs
{

enum class PresentMode : u8
{
    Pipelined, // flip from the VBLANK handler; begin_frame waits for it
    Immediate, // wait for the vsync, then flip
};

// Which buffer: the one being drawn, or the one on screen (32/16's PSMCT16S display buffer).
enum class Target : u8
{
    Draw,
    Displayed,
};

struct PresentStats
{
    u32 presents = 0;
    u32 vsyncs = 0;
    u64 vsync_cycles = 0; // EE cycles asleep in vsync waits
};

class Device final
{
public:
    Device() = default;
    ~Device() { shutdown(); }

    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    // Resolves Standard::Auto from the console's ROM, resets the paths into the GS, sets the CRT
    // mode, clears every buffer to `background` and only then turns the output on, so whatever
    // VRAM held never scans out. False when the mode is invalid (validate()).
    bool init(const DisplayMode& mode, Color background = Color::opaque(0, 0, 0));
    void shutdown();

    // Between frames only: drains, then shuts down and inits again in the new mode (never lays
    // buffers out again under a running GS, gs-renderer.md). The VU program and every texture in
    // VRAM are gone afterwards.
    bool restart(const DisplayMode& mode);

    bool initialized() const { return m_initialized; }
    const DisplayMode& mode() const { return m_mode; } // Standard resolved
    const VramLayout& layout() const { return m_layout; }
    u32 width() const { return m_layout.width; }
    u32 height() const { return m_layout.height; } // the buffers' lines (half the picture in FRAME)

    // The window coordinates of the buffers' top-left pixel (XYOFFSET), centred on 2048.
    u32 origin_x() const { return kWindowCenter - m_layout.width / 2; }
    u32 origin_y() const { return kWindowCenter - m_layout.height / 2; }

    // Context 1's environment for the target buffer: FRAME, ZBUF, XYOFFSET, SCISSOR, TEST (ZTE 1,
    // GEQUAL; ALWAYS without depth), ALPHA (straight), dither on 16-bit targets, COLCLAMP,
    // PRMODECONT, TEXA. Inside an A+D run.
    void write_frame_state(GifWriter& writer, Target target) const;

    // The draw buffers' ZBUF value, depth writes on or masked (a later pass over drawn pixels, 2D).
    // Without a depth buffer (DepthFormat::None) it is always masked.
    u64 depth_register(bool write) const;

    // TEST for a 3D draw: ZTE 1 with GEQUAL, or ALWAYS without a depth buffer, where draws paint
    // in the order they come (ZTE 0 is prohibited: gs-renderer.md).
    u64 depth_test_register() const;
    bool has_depth() const { return m_layout.has_depth; }

    // One sprite over the whole buffer in `color`, depth to 0 (the far plane: near is the largest
    // value, ZTEST GEQUAL). Inside an A+D run, after write_frame_state.
    void write_clear(GifWriter& writer, Color color) const;

    // A HOST->LOCAL transfer of `pixels` to `block` (in a buffer `width_64` wide), then TEXFLUSH,
    // over PATH3; returns once the GIF has read them. pixels: qword aligned, whole qwords.
    void upload_image(std::span<const Qword> pixels, u32 block, u32 width_64, Psm psm, u32 width, u32 height);

    // Waits for the next vsync start, asleep (the VBLANK_S semaphore).
    void wait_vsync();

    // Applies a pending pipelined flip before the frame draws into the old front buffer.
    void begin_frame();

    // The drawing is finished (its FINISH waited for): show it. present(Immediate) is
    // show(finish_drawing()).
    void present(PresentMode mode);

    // Pipelined frames (dma::Frames) split present in two. finish_drawing(): the frame drawing into
    // the draw buffer has been built, so the next one draws into the other buffer (32/16 has one);
    // returns the buffer to show. show(buffer): once that frame's FINISH is through, waits for the
    // next vsync and flips to it (32/16: copies it into the display buffer).
    u32 finish_drawing();
    void show(u32 buffer);

    // The target buffer's pixels as RGB8 rows (width() x height() x 3 bytes): a LOCAL->HOST
    // transfer read back through VIF1 (gs-renderer.md, VRAM readback). Nothing may be in flight.
    // False, with every register restored, when a step times out.
    bool capture(Target target, std::span<u8> rgb);

    // A rectangle of any buffer (base block, width in 64 pixels, format) read back as the GS
    // stores it, `width` x `height` pixels row-major into `out` (Align64, at least the bytes in
    // whole 64-byte lines: width * height * bits / 8 must be a multiple of 64, and at most 65,535
    // qwords). Reading blocks as PSMCT32 64 wide (buffer_width 1) gives a run of blocks exactly as
    // VRAM holds them. Nothing may be in flight; false, with every register restored, on a timeout.
    bool read_vram(u32 block, u32 buffer_width, Psm psm, u32 x, u32 y, u32 width, u32 height, std::span<Qword> out);

    const PresentStats& stats() const { return m_stats; }

private:
    void set_display_buffer(u32 page, Psm psm);
    void clear_all_buffers(Color color);
    void copy_to_display();

    DisplayMode m_mode;
    VramLayout m_layout;
    Color m_background = Color::opaque(0, 0, 0);
    u64 m_previous_imr = 0;
    u32 m_draw = 1; // index into layout().draw_page: the buffer being drawn
    PresentStats m_stats;
    bool m_initialized = false;
};

// Waits for the GS's FINISH event (a FINISH register written behind the drawing), then clears it.
// A stall dump after a second with EMBER_ENABLE_GPU_DUMP (wait.hpp).
void wait_finish(const char* what);

// The console's own standard, from its ROM name (as libgraph and gsKit read it).
Standard console_standard();

} // namespace ember::gfx::gs
