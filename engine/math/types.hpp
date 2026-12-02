// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: types.hpp
// Brief: Math value types. Only what the renderer needs so far (Vec2, Color); milestone M1 adds
//        the rest (Vec3/Vec4, Quat, Mat4, bounds) here, per docs/architecture/core.md §5.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember
{

struct Vec2
{
    f32 x;
    f32 y;
};

// The alpha value that means fully opaque, in the platform's native scale. The GS blends with
// (A - B) * alpha >> 7, so 0x80 is 1.0 on the PS2; PC colours are UNORM8, so 0xFF is 1.0.
// Colours store alpha in this scale, so no backend has to convert it.
#if EMBER_PLATFORM_PS2
constexpr u8 kColorAlphaOpaque = 0x80;
#else  // EMBER_PLATFORM_PS2
constexpr u8 kColorAlphaOpaque = 0xFF;
#endif // EMBER_PLATFORM_PS2

// An 8-bit RGBA colour. Build colours with opaque() and translucent() so alpha is in the
// native scale; a raw alpha byte means different things on each platform.
struct Color
{
    u8 r;
    u8 g;
    u8 b;
    u8 a;

    static constexpr Color opaque(u8 red, u8 green, u8 blue) { return Color{ red, green, blue, kColorAlphaOpaque }; }

    // alpha is the opacity in [0, 1].
    static constexpr Color translucent(u8 red, u8 green, u8 blue, f32 alpha)
    {
        const f32 clamped = alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha);
        return Color{ red, green, blue, static_cast<u8>(clamped * static_cast<f32>(kColorAlphaOpaque) + 0.5f) };
    }
};

static_assert(sizeof(Vec2) == 8);
static_assert(sizeof(Color) == 4);

} // namespace ember
