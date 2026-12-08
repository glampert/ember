// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: color_tests.cpp
// Brief: Color factories produce alpha in the platform's native scale.
// ================================================================================================

#include "ember/engine/math/types.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;

EMBER_TEST(Color, OpaqueUsesTheNativeScale)
{
#if EMBER_PLATFORM_PS2
    EMBER_CHECK_EQ(kColorAlphaOpaque, 0x80u); // GS: 0x80 is 1.0
#else                                         // EMBER_PLATFORM_PS2
    EMBER_CHECK_EQ(kColorAlphaOpaque, 0xFFu);
#endif                                        // EMBER_PLATFORM_PS2

    constexpr Color color = Color::opaque(10, 20, 30);
    EMBER_CHECK_EQ(color.r, 10u);
    EMBER_CHECK_EQ(color.g, 20u);
    EMBER_CHECK_EQ(color.b, 30u);
    EMBER_CHECK_EQ(color.a, kColorAlphaOpaque);
}

EMBER_TEST(Color, TranslucentScalesAndClamps)
{
    EMBER_CHECK_EQ(Color::translucent(0, 0, 0, 1.0f).a, kColorAlphaOpaque);
    EMBER_CHECK_EQ(Color::translucent(0, 0, 0, 0.0f).a, 0u);
    EMBER_CHECK_EQ(Color::translucent(0, 0, 0, 0.5f).a, (kColorAlphaOpaque + 1u) / 2u); // 64 on PS2, 128 on PC
    EMBER_CHECK_EQ(Color::translucent(0, 0, 0, 2.0f).a, kColorAlphaOpaque);
    EMBER_CHECK_EQ(Color::translucent(0, 0, 0, -1.0f).a, 0u);
}

EMBER_TEST(Rgb555, PacksFiveBitChannelsAndTheAlphaBit)
{
    // Red in bits 0-4, green 5-9, blue 10-14, alpha 15 (PSMCT16 and the memory card icon).
    EMBER_CHECK_EQ(Rgb555::from_rgb(0xFF, 0, 0).bits, 0x801Fu);
    EMBER_CHECK_EQ(Rgb555::from_rgb(0, 0xFF, 0).bits, 0x83E0u);
    EMBER_CHECK_EQ(Rgb555::from_rgb(0, 0, 0xFF).bits, 0xFC00u);
    EMBER_CHECK_EQ(Rgb555::from_rgb(0, 0, 0, false).bits, 0u);

    // 8 -> 5 bits truncates: 0x07 is still 0, 0x08 is 1.
    EMBER_CHECK_EQ(Rgb555::from_rgb(0x07, 0, 0, false).bits, 0u);
    EMBER_CHECK_EQ(Rgb555::from_rgb(0x08, 0, 0, false).bits, 1u);
}

EMBER_TEST(Rgb555, WidensBackToEightBits)
{
    const Rgb555 color = Rgb555::from_rgb(0xFF, 0x80, 0x00);
    EMBER_CHECK_EQ(color.r(), 0xFFu);
    EMBER_CHECK_EQ(color.g(), 0x84u); // 16 << 3 | 16 >> 2
    EMBER_CHECK_EQ(color.b(), 0u);
    EMBER_CHECK(color.alpha());

    // Every 5-bit value survives a round trip.
    for (u32 value = 0; value < 32; ++value)
    {
        const u8 eight = static_cast<u8>(value << 3);
        EMBER_CHECK_EQ(Rgb555::from_rgb(eight, eight, eight).r() >> 3, value);
        EMBER_CHECK_EQ(Rgb555::from_rgb(eight, eight, eight).b() >> 3, value);
    }
}

EMBER_TEST(Rgb555, ConvertsFromAndToColor)
{
    EMBER_CHECK(Rgb555::from_color(Color::opaque(1, 2, 3)).alpha());
    EMBER_CHECK(!Rgb555::from_color(Color::translucent(1, 2, 3, 0.25f)).alpha());
    EMBER_CHECK(Rgb555::from_color(Color::translucent(1, 2, 3, 0.75f)).alpha());

    const Color back = Rgb555::from_rgb(0xF8, 0x08, 0x40).to_color();
    EMBER_CHECK_EQ(back.r, 0xFFu);
    EMBER_CHECK_EQ(back.g, 0x08u);
    EMBER_CHECK_EQ(back.b, 0x42u);
    EMBER_CHECK_EQ(back.a, kColorAlphaOpaque);
    EMBER_CHECK_EQ(Rgb555::from_rgb(0, 0, 0, false).to_color().a, 0u);
}
