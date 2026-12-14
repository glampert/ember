// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: types.hpp
// Brief: Renderer value types shared by the common renderer and the platform backends.
// ================================================================================================
#pragma once

#include "ember/engine/math/types.hpp"
#include "ember/engine/types.hpp"

namespace ember::renderer
{

struct SplashImage;

// The display mode (rendering.md §1.1). The PS2 maps it to gfx::gs::DisplayMode; the PC shows a
// window of Config's size and ignores the rest.
enum class VideoStandard : u8
{
    Auto, // the console's own
    Ntsc,
    Pal,
};

enum class VideoOutput : u8
{
    Interlaced,     // 480i/576i
    Progressive480, // 480p (FRAME mode)
};

enum class Interlace : u8
{
    Field, // a full-height buffer, flicker-filtered
    Frame, // a half-height buffer shown on both fields: the fill-rate fallback
};

enum class FrameFormat : u8
{
    Color16,          // 16/16: most texture VRAM, 1-bit alpha, dithered
    Color32Display16, // 32/16: 32-bit blending, a 16-bit display buffer
    Color32,          // 32/32: best quality
};

enum class DepthFormat : u8
{
    Depth16,
    Depth32, // 32-bit colour only
};

// The PC's drawing size (D-57). The PC draws into a target of its own and scales it into the window
// (nearest, aspect kept). The PS2 ignores this.
enum class PcResolution : u8
{
    Console, // the PS2 canvas for the mode: 640x448 NTSC (and Auto), 640x512 PAL, 640x480 480p
    Window,  // the window's size in pixels, following resizes
    Fixed,   // pc_width x pc_height
};

struct DisplayConfig
{
    VideoOutput output = VideoOutput::Interlaced;
    VideoStandard standard = VideoStandard::Auto;
    Interlace interlace = Interlace::Field;
    FrameFormat frame_format = FrameFormat::Color32; // 32/32 with a 16-bit (PSMZ16S) depth buffer
    DepthFormat depth_format = DepthFormat::Depth16;

    PcResolution pc_resolution = PcResolution::Console;
    u16 pc_width = 0; // PcResolution::Fixed only
    u16 pc_height = 0;
};

// Whether the PC turns on Vulkan validation by default: in Debug builds (debug, asan, coverage),
// not in Profile or Release. The code is in every build; Config::gpu_validation picks.
constexpr bool kGpuValidationDefault = EMBER_BUILD_PROFILE == 0 && EMBER_BUILD_RELEASE == 0;

struct Config
{
    // The PC window's size in points. The drawing size comes from display (Renderer::width/height).
    u16 width = 640;
    u16 height = 448;

    DisplayConfig display;

    // The boot splash: shown by init until the first frame presents. nullptr is Ember's logo.
    const SplashImage* splash = nullptr;

    // PC: the Vulkan validation layer, when it is installed. The PS2 ignores it.
    bool gpu_validation = kGpuValidationDefault;

    // PS2: build frame N+1 while frame N draws (D-58); false waits for each frame's chain before
    // the next is built (--serial-frames), for profiling and debugging. The PC ignores it.
    bool pipelined_frames = true;
};

// A 2D vertex: position in pixels (origin at the top-left corner, y down) and a colour with
// alpha in the platform's native scale (Color::opaque / Color::translucent).
struct CanvasVertex
{
    Vec2 position;
    Color color;
};

static_assert(sizeof(CanvasVertex) == 12);

// Canvas capacity per frame. Fixed storage: no containers or heap before milestone M1.
constexpr u32 kMaxCanvasVertices = 3 * 256;

// One frame as the backend consumes it. Engine-internal.
struct FrameData
{
    Color clear_color;
    const CanvasVertex* vertices;
    u32 vertex_count; // A multiple of 3: a triangle list.
};

} // namespace ember::renderer
