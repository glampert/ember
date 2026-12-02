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
