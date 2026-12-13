// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: fit.hpp
// Brief: Where the frame goes in the window: the largest rectangle with the frame's aspect that
//        fits, centred, in whole pixels (letterboxed or pillarboxed). The present pass samples the
//        frame into it with the nearest filter (D-57). Pure, so the host tests check it.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::gfx::vk
{

struct FitRect
{
    u32 x = 0;
    u32 y = 0;
    u32 width = 0;
    u32 height = 0;
};

// The rectangle of a `dst_width` x `dst_height` window that a `src_width` x `src_height` frame fills.
// Empty when either size is 0. The scaled side is rounded down, and never below one pixel.
constexpr FitRect fit_nearest(u32 src_width, u32 src_height, u32 dst_width, u32 dst_height)
{
    if (src_width == 0 || src_height == 0 || dst_width == 0 || dst_height == 0)
    {
        return {};
    }

    // Cross-multiplied in 64 bits: which side limits the scale.
    const u64 wide = static_cast<u64>(dst_width) * src_height;
    const u64 tall = static_cast<u64>(dst_height) * src_width;

    FitRect rect;
    if (wide >= tall)
    {
        // The window is wider than the frame: full height, bars left and right.
        rect.height = dst_height;
        rect.width = static_cast<u32>(tall / src_height);
    }
    else
    {
        rect.width = dst_width;
        rect.height = static_cast<u32>(wide / src_width);
    }

    rect.width = rect.width == 0 ? 1 : rect.width;
    rect.height = rect.height == 0 ? 1 : rect.height;
    rect.x = (dst_width - rect.width) / 2;
    rect.y = (dst_height - rect.height) / 2;
    return rect;
}

} // namespace ember::gfx::vk
