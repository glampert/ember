// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: icon_tests.cpp
// Brief: The save icon encoders (engine/sys/save/icon.hpp): Shift-JIS titles, icon.sys's layout,
//        the default square .icn and a game's own generator. On the PS2, byte for byte against
//        ps2sdk's strcpy_sjis and its mcIcon struct.
// ================================================================================================

#include "ember/engine/sys/save/icon.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

#if EMBER_PLATFORM_PS2
    #include <libmc.h>
    #include <sjis.h>

    #include <cstddef>
#endif // EMBER_PLATFORM_PS2

using namespace ember;
using namespace ember::sys;
using namespace ember::sys::save;

namespace
{

u32 get_u32(const u8* bytes)
{
    return static_cast<u32>(bytes[0] | bytes[1] << 8 | bytes[2] << 16 | bytes[3] << 24);
}

s16 get_s16(const u8* bytes)
{
    return static_cast<s16>(bytes[0] | bytes[1] << 8);
}

// A checkerboard, and a triangle: what a game overrides.
class TestIcon final : public IconGenerator
{
public:
    void texture(std::span<Rgb555> texels) const override
    {
        for (u32 i = 0; i < texels.size(); ++i)
        {
            const bool dark = ((i / kIconTextureSize / 16) + (i % kIconTextureSize / 16)) % 2 == 0;
            texels[i] = dark ? Rgb555::from_rgb(0, 0, 0) : Rgb555::from_rgb(0xFF, 0xFF, 0xFF);
        }
    }

    u32 vertex_count() const override { return 3; }

    void vertices(std::span<IconVertex> out) const override
    {
        out[0].position = Vec3{ 0.0f, -2.0f, 0.0f };
        out[1].position = Vec3{ 1.0f, 0.0f, 0.0f };
        out[2].position = Vec3{ -1.0f, 0.0f, 0.0f };
        for (IconVertex& vertex : out)
        {
            vertex.normal = Vec3{ 0.0f, 0.0f, -1.0f };
            vertex.uv = Vec2{ 0.5f, 0.25f };
            vertex.color = Color::opaque(0xFF, 0x00, 0x80);
        }
    }
};

// Only the texture changes: the default square stays.
class TextureOnlyIcon final : public IconGenerator
{
public:
    void texture(std::span<Rgb555> texels) const override
    {
        for (Rgb555& texel : texels)
        {
            texel = Rgb555::from_rgb(0x10, 0x20, 0x30);
        }
    }
};

class OutOfRangeIcon final : public IconGenerator
{
public:
    u32 vertex_count() const override { return 3; }
    void vertices(std::span<IconVertex> out) const override
    {
        out[0].position = Vec3{ 8.0f, 0.0f, 0.0f }; // 4.12 stops just short of 8
        out[1].position = Vec3{ 0.0f, 0.0f, 0.0f };
        out[2].position = Vec3{ 0.0f, 0.0f, 0.0f };
    }
};

class NotTrianglesIcon final : public IconGenerator
{
public:
    u32 vertex_count() const override { return 4; }
};

} // namespace

EMBER_TEST(SaveIcon, ShiftJisTitles)
{
    EMBER_CHECK_EQ(save::detail::ascii_to_sjis('A'), 0x8260u);
    EMBER_CHECK_EQ(save::detail::ascii_to_sjis('Z'), 0x8279u);
    EMBER_CHECK_EQ(save::detail::ascii_to_sjis('a'), 0x8281u);
    EMBER_CHECK_EQ(save::detail::ascii_to_sjis('z'), 0x829Au);
    EMBER_CHECK_EQ(save::detail::ascii_to_sjis('0'), 0x824Fu);
    EMBER_CHECK_EQ(save::detail::ascii_to_sjis('9'), 0x8258u);
    EMBER_CHECK_EQ(save::detail::ascii_to_sjis(' '), 0x8140u);
    EMBER_CHECK_EQ(save::detail::ascii_to_sjis(','), 0x8143u);
    EMBER_CHECK_EQ(save::detail::ascii_to_sjis('\n'), 0u);
    EMBER_CHECK_EQ(save::detail::ascii_to_sjis('\x7F'), 0u);

    // Every printable character has a full-width form.
    for (char c = ' '; c < '\x7F'; ++c)
    {
        EMBER_CHECK(save::detail::ascii_to_sjis(c) != 0);
    }
}

EMBER_TEST(SaveIcon, IconSysLayout)
{
    IconStyle style;
    style.title_line1 = "Ember";
    style.title_line2 = "Saves";
    style.background[0] = Color::opaque(1, 2, 3);

    u8 sys[kIconSysBytes];
    EMBER_REQUIRE(encode_icon_sys(style, sys));
    EMBER_CHECK(std::memcmp(sys, "PS2D", 4) == 0);
    EMBER_CHECK_EQ(sys[6], 10u); // the second line starts after 5 two-byte characters
    EMBER_CHECK_EQ(get_u32(sys + 12), 0x60u);
    EMBER_CHECK_EQ(get_u32(sys + 16), 1u); // the top-left corner's red, green, blue
    EMBER_CHECK_EQ(get_u32(sys + 20), 2u);
    EMBER_CHECK_EQ(get_u32(sys + 24), 3u);
    EMBER_CHECK_EQ(get_u32(sys + 80), 0x3F000000u);  // the first light's direction: 0.5
    EMBER_CHECK_EQ(get_u32(sys + 176), 0x3F000000u); // ambient 0.5

    // "E" in Shift-JIS, then "S" where the second line starts, then the terminator.
    EMBER_CHECK_EQ(sys[192], 0x82u);
    EMBER_CHECK_EQ(sys[193], 0x64u);
    EMBER_CHECK_EQ(sys[192 + 10], 0x82u);
    EMBER_CHECK_EQ(sys[192 + 11], 0x72u);
    EMBER_CHECK_EQ(sys[192 + 20], 0u);
    EMBER_CHECK(std::strcmp(reinterpret_cast<const char*>(sys + 260), "icon.icn") == 0);
    EMBER_CHECK(std::strcmp(reinterpret_cast<const char*>(sys + 324), "icon.icn") == 0);
    EMBER_CHECK(std::strcmp(reinterpret_cast<const char*>(sys + 388), "icon.icn") == 0);
}

EMBER_TEST(SaveIcon, TitlesMustFit)
{
    IconStyle style;
    style.title_line1 = "0123456789ABCDEF";
    style.title_line2 = "0123456789ABCDEFG"; // 33 together: the most
    u8 sys[kIconSysBytes];
    EMBER_CHECK(encode_icon_sys(style, sys));

    style.title_line2 = "0123456789ABCDEFGH";
    EMBER_CHECK(!encode_icon_sys(style, sys));

    style.title_line2 = "two\nlines"; // no control characters
    EMBER_CHECK(!encode_icon_sys(style, sys));
}

EMBER_TEST(SaveIcon, DefaultSquare)
{
    const IconGenerator square;
    Array<u8> icon;
    EMBER_REQUIRE(encode_icon(square, mem::Tag::Tests, icon));

    // Header, 12 vertices, the still animation, a 128x128 16-bit texture.
    EMBER_CHECK_EQ(icon.size(), 20u + 12u * 24u + 44u + 32768u);
    EMBER_CHECK_EQ(get_u32(icon.data()), 0x00010000u);
    EMBER_CHECK_EQ(get_u32(icon.data() + 4), 1u);
    EMBER_CHECK_EQ(get_u32(icon.data() + 8), 0x07u);
    EMBER_CHECK_EQ(get_u32(icon.data() + 12), 0x3F800000u);
    EMBER_CHECK_EQ(get_u32(icon.data() + 16), 12u);

    // The first corner: (-1.5, -3, 0) in 4.12, facing -Z, UV (0, 0), white at 0x80 = 1.0.
    const u8* vertex = icon.data() + 20;
    EMBER_CHECK_EQ(get_s16(vertex + 0), static_cast<s16>(-6144));
    EMBER_CHECK_EQ(get_s16(vertex + 2), static_cast<s16>(-12288));
    EMBER_CHECK_EQ(get_s16(vertex + 4), 0);
    EMBER_CHECK_EQ(get_s16(vertex + 12), static_cast<s16>(-4096));
    EMBER_CHECK_EQ(vertex[20], 0x80u);
    EMBER_CHECK_EQ(vertex[23], 0x80u);

    // Each triangle twice, the second wound the other way: (a, b, c) then (a, c, b).
    EMBER_CHECK(std::memcmp(vertex, vertex + 3 * 24, 24) == 0);
    EMBER_CHECK(std::memcmp(vertex + 1 * 24, vertex + 5 * 24, 24) == 0);
    EMBER_CHECK(std::memcmp(vertex + 2 * 24, vertex + 4 * 24, 24) == 0);

    // The still animation: tag 1, one frame of one key.
    const u8* animation = vertex + 12 * 24;
    EMBER_CHECK_EQ(get_u32(animation), 1u);
    EMBER_CHECK_EQ(get_u32(animation + 16), 1u);
    EMBER_CHECK_EQ(get_u32(animation + 40), 0x3F800000u);

    // A plain texture with the alpha bit set.
    const u8* texture = animation + 44;
    EMBER_CHECK(std::memcmp(texture, texture + 2, 32766) == 0);
    EMBER_CHECK((texture[1] & 0x80u) != 0);
}

EMBER_TEST(SaveIcon, GamesOverrideWhatTheyWant)
{
    Array<u8> icon;
    const TestIcon custom;
    EMBER_REQUIRE(encode_icon(custom, mem::Tag::Tests, icon));
    EMBER_CHECK_EQ(get_u32(icon.data() + 16), 3u);

    const u8* vertex = icon.data() + 20;
    EMBER_CHECK_EQ(get_s16(vertex + 2), static_cast<s16>(-8192));
    EMBER_CHECK_EQ(get_s16(vertex + 16), static_cast<s16>(2048)); // u 0.5
    EMBER_CHECK_EQ(get_s16(vertex + 18), static_cast<s16>(1024)); // v 0.25
    EMBER_CHECK_EQ(vertex[20], 0x80u);                            // red 255 -> 0x80
    EMBER_CHECK_EQ(vertex[21], 0u);
    EMBER_CHECK_EQ(vertex[22], 0x40u); // 0x80 -> 0x40

    const u8* texture = vertex + 3 * 24 + 44;
    EMBER_CHECK_EQ(texture[0] | texture[1] << 8, 0x8000);   // black, opaque
    EMBER_CHECK_EQ(texture[32] | texture[33] << 8, 0xFFFF); // texel 16: white

    // Only the texture overridden: the square's 12 vertices with the game's texels.
    Array<u8> textured;
    const TextureOnlyIcon texture_only;
    EMBER_REQUIRE(encode_icon(texture_only, mem::Tag::Tests, textured));
    EMBER_CHECK_EQ(get_u32(textured.data() + 16), 12u);
    const u8* texel = textured.data() + 20 + 12 * 24 + 44;
    EMBER_CHECK_EQ(texel[0] | texel[1] << 8, Rgb555::from_rgb(0x10, 0x20, 0x30).bits);
}

EMBER_TEST(SaveIcon, MalformedIconsAreRefused)
{
    Array<u8> icon;
    const OutOfRangeIcon out_of_range;
    EMBER_CHECK(!encode_icon(out_of_range, mem::Tag::Tests, icon));

    Array<u8> other;
    const NotTrianglesIcon not_triangles;
    EMBER_CHECK(!encode_icon(not_triangles, mem::Tag::Tests, other));
}

#if EMBER_PLATFORM_PS2

EMBER_TEST(SaveIcon, MatchesTheSdk)
{
    // ps2sdk's own conversion, for what its table covers: letters, digits, its punctuation.
    const char* text = "AZaz09 []-.+*/!\"#$%&'()=|\\?_{}@;:<>`";
    short sdk[64] = {};
    strcpy_sjis(sdk, text);
    for (u32 i = 0; text[i] != '\0'; ++i)
    {
        const u16 ours = save::detail::ascii_to_sjis(text[i]);
        const u8* theirs = reinterpret_cast<const u8*>(&sdk[i]);
        EMBER_CHECK_EQ(static_cast<u32>(theirs[0] << 8 | theirs[1]), static_cast<u32>(ours));
    }

    // Our offsets are libmc's mcIcon's.
    static_assert(sizeof(mcIcon) == kIconSysBytes);
    EMBER_CHECK_EQ(offsetof(mcIcon, nlOffset), 6u);
    EMBER_CHECK_EQ(offsetof(mcIcon, trans), 12u);
    EMBER_CHECK_EQ(offsetof(mcIcon, bgCol), 16u);
    EMBER_CHECK_EQ(offsetof(mcIcon, lightDir), 80u);
    EMBER_CHECK_EQ(offsetof(mcIcon, lightCol), 128u);
    EMBER_CHECK_EQ(offsetof(mcIcon, lightAmbient), 176u);
    EMBER_CHECK_EQ(offsetof(mcIcon, title), 192u);
    EMBER_CHECK_EQ(offsetof(mcIcon, view), 260u);
    EMBER_CHECK_EQ(offsetof(mcIcon, copy), 324u);
    EMBER_CHECK_EQ(offsetof(mcIcon, del), 388u);
}

#endif // EMBER_PLATFORM_PS2
