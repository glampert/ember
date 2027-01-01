// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: backend.hpp
// Brief: The platform renderer backend: one declaration, one definition per platform
//        (engine/ps2/renderer/backend.cpp: gfx::gs::Device, Ember's GIF/VIF/DMA encoders and VU1;
//        engine/pc/renderer/vk/backend.cpp: Vulkan, D-45). Same class and members everywhere.
//
// The backends keep their state in their own .cpp and a private backend.hpp beside it, so neither
// the SDK headers nor Vulkan's leak into code that includes the renderer. There is one renderer
// per process.
// ================================================================================================
#pragma once

#include "ember/engine/renderer/image.hpp"
#include "ember/engine/renderer/types.hpp"

namespace ember::sys
{
class Window;
} // namespace ember::sys

namespace ember::renderer
{

class Backend final
{
public:
    Backend() = default;
    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;

    // Brings the display up in config.display's mode and shows the splash until the first submit.
    // PC: a window that was never initialized runs headless (draws and captures, presents nothing).
    bool init(const Config& config, sys::Window& window);
    void shutdown();

    // Checks a display mode now and switches to it at the next begin_frame (PS2: a full GS
    // restart). False, with the mode unchanged, when the GS cannot run it. PC: any mode is
    // accepted; it sets the drawing size (PcResolution) and the depth format.
    bool set_display(const DisplayConfig& display);

    // Before the frame is recorded: a pending display change, a pipelined flip.
    void begin_frame();

    // Draws the frame and presents it: on PS2 it waits for the next vsync, on PC it presents
    // through a FIFO swapchain (which also paces to the display). With `capture`, the frame is
    // also copied into it (left invalid when that failed).
    void submit(const FrameData& frame, Image* capture);

    // What is on screen now, outside a frame (the splash before the first frame); false when it
    // could not be read.
    bool capture_displayed(Image& out);

    // Textures and palettes at the renderer's indices (its pools' slots), validated by the
    // renderer. create_texture: false when the platform cannot hold it (logged).
    bool create_texture(u32 index, const TextureDesc& desc);
    bool create_cooked_texture(u32 index, const CookedTextureDesc& desc); // checked by the renderer
    void update_texture(u32 index, const TextureDesc& desc); // outside a frame: the same format and size, new pixels
    void destroy_texture(u32 index);                         // outside a frame; the pixels are the caller's on return

    // Color Palettes (CLUTs):
    void create_palette(u32 index);
    void update_palette(u32 index, std::span<const PaletteColor, kPaletteColors> colors);
    void update_palette_clut(u32 index, std::span<const u32, kPaletteColors> clut); // CSM1 order, GS alpha
    void destroy_palette(u32 index);

    // Static meshes at the renderer's indices, validated by the renderer (a triangle list, indices
    // in range). create_static_mesh: false when the platform cannot hold it (logged).
    bool create_static_mesh(u32 index, const StaticMeshDesc& desc);
    void destroy_static_mesh(u32 index); // outside a frame

    // Displaced surfaces at the renderer's indices, validated by the renderer (a well-formed image,
    // a positive extent). The image stays the caller's and alive until destroy. false when the
    // platform cannot hold the surface (logged).
    bool create_displaced_surface(u32 index, const DisplacedSurfaceDesc& desc);
    void destroy_displaced_surface(u32 index); // outside a frame

    // The texture VRAM and the last frame's texture uploads (PS2; empty on the PC).
    TextureStats texture_stats() const;

    // The drawing size in pixels: the canvas's coordinate space (PC: from PcResolution, updated at
    // begin_frame).
    u16 width() const { return m_width; }
    u16 height() const { return m_height; }

private:
    u16 m_width = 0;
    u16 m_height = 0;
    bool m_initialized = false;
};

} // namespace ember::renderer
