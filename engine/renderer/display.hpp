// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: display.hpp
// Brief: Display sizes shared by both backends: the PS2 canvas a mode draws on (which the PC also
//        draws by default, so captures compare pixel for pixel), and the PC resolution flag.
// ================================================================================================
#pragma once

#include "ember/engine/renderer/types.hpp"

namespace ember::renderer
{

struct CanvasSize
{
    u16 width = 0;
    u16 height = 0;
};

// The PS2 canvas: 640 by the lines the picture shows (NTSC 448, PAL 512, 480p 480), and 1280x720
// at 720p and 1920x1024 at 1080i (two 512-line fields, D-72). Auto is NTSC here; the PS2 resolves
// it from the console's region first. FRAME mode keeps display pixels.
constexpr CanvasSize console_canvas_size(const DisplayConfig& display)
{
    if (display.output == VideoOutput::Progressive480)
    {
        return { 640, 480 };
    }
    if (display.output == VideoOutput::Progressive720)
    {
        return { 1280, 720 };
    }
    if (display.output == VideoOutput::Interlaced1080)
    {
        return { 1920, 1024 };
    }
    return { 640, display.standard == VideoStandard::Pal ? u16{ 512 } : u16{ 448 } };
}

// The limits of PcResolution::Fixed, per side.
constexpr u16 kMinPcResolution = 16;
constexpr u16 kMaxPcResolution = 8192;

// --pc-resolution: "console", "window" or "<width>x<height>" (within the limits above). False,
// leaving `display` unchanged, for anything else.
bool parse_pc_resolution(const char* text, DisplayConfig& display);

} // namespace ember::renderer
