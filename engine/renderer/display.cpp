// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: display.cpp
// Brief: The --pc-resolution parser.
// ================================================================================================

#include "ember/engine/renderer/display.hpp"

#include <cstring>

namespace ember::renderer
{
namespace
{

// Decimal digits up to `end` (or the terminator), within the PC resolution limits.
bool parse_side(const char* text, char end, const char** next, u16* side)
{
    u32 value = 0;
    u32 digits = 0;
    while (*text >= '0' && *text <= '9')
    {
        value = value * 10 + static_cast<u32>(*text - '0');
        ++digits;
        ++text;

        if (value > kMaxPcResolution)
        {
            return false;
        }
    }

    if (digits == 0 || *text != end || value < kMinPcResolution)
    {
        return false;
    }

    *next = text;
    *side = static_cast<u16>(value);
    return true;
}

} // namespace

bool parse_pc_resolution(const char* text, DisplayConfig& display)
{
    if (text == nullptr)
    {
        return false;
    }

    if (std::strcmp(text, "console") == 0)
    {
        display.pc_resolution = PcResolution::Console;
        return true;
    }
    if (std::strcmp(text, "window") == 0)
    {
        display.pc_resolution = PcResolution::Window;
        return true;
    }

    const char* next = nullptr;
    u16 width = 0;
    u16 height = 0;
    if (!parse_side(text, 'x', &next, &width) || !parse_side(next + 1, '\0', &next, &height))
    {
        return false;
    }

    display.pc_resolution = PcResolution::Fixed;
    display.pc_width = width;
    display.pc_height = height;
    return true;
}

} // namespace ember::renderer
