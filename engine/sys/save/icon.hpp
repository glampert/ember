// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: icon.hpp
// Brief: What the PS2's browser shows for a game's saves (system.md §4): icon.sys (the title, the
//        background, the lights) and the 3D icon (an .icn file), built from an IconGenerator the
//        game may implement. The encoders are plain code with the same bytes on both platforms;
//        save storage calls them only for memory cards, so a PC game never runs its generator.
//
// The .icn format is not in the SDK. The layout follows the community's documentation (the one
// bmp2icon-style tools write), as quake2-ps2 used it:
//   header     magic 0x00010000, shapes 1, texture type 0x07 (uncompressed), 1.0f, vertex count
//   vertices   position s16 x4, normal s16 x4, UV s16 x2 (4.12 fixed point), RGBA u8 (0x80 = 1.0)
//   animation  a still: one frame of one key
//   texture    128x128 texels of Rgb555 (the browser draws it opaque, ignoring the alpha bit)
// Icon space has Y pointing down, with the icon standing on Y = 0; the browser turns it about Y.
// ================================================================================================
#pragma once

#include "ember/engine/containers/array.hpp"
#include "ember/engine/math/types.hpp"

#include <span>

namespace ember::sys::save
{

constexpr u32 kIconTextureSize = 128;
constexpr u32 kIconTexels = kIconTextureSize * kIconTextureSize;
constexpr u32 kIconSysBytes = 964;
constexpr u32 kMaxIconVertices = 3 * 1024;
constexpr u32 kMaxIconTitleChars = 33; // both lines; Shift-JIS doubles them to fit 68 bytes

// Positions, normals and UVs must lie within (-8, 8) to fit 4.12 fixed point.
struct IconVertex
{
    Vec3 position;
    Vec3 normal;
    Vec2 uv; // (0, 0) the texture's top left, (1, 1) its bottom right
    Color color = Color::opaque(0xFF, 0xFF, 0xFF);
};

// What a game's save icon looks like. The defaults are a plain square, so a game overrides only
// what it wants. Called on the main thread, once per run, before the first save to a card.
class IconGenerator
{
public:
    IconGenerator() = default;
    virtual ~IconGenerator() = default;

    IconGenerator(const IconGenerator&) = delete;
    IconGenerator& operator=(const IconGenerator&) = delete;

    // kIconTexels texels, row by row from the top. Default: one colour.
    virtual void texture(std::span<Rgb555> texels) const;

    // A multiple of 3, at most kMaxIconVertices. Default: 12, a square with both windings (whether
    // the browser culls back faces is not known, so both sides show either way).
    virtual u32 vertex_count() const;

    // vertex_count() vertices, three per triangle. Default: the square, 3 wide and 3 tall.
    virtual void vertices(std::span<IconVertex> out) const;
};

struct IconStyle
{
    // Printable ASCII, both lines together at most kMaxIconTitleChars. Line 2 may be empty.
    const char* title_line1 = "Ember";
    const char* title_line2 = "Saved Games";
    Color background[4] = { Color::opaque(0x60, 0x24, 0x14), Color::opaque(0x60, 0x24, 0x14),
                            Color::opaque(0x14, 0x08, 0x04), Color::opaque(0x14, 0x08, 0x04) }; // TL, TR, BL, BR
};

constexpr const char* kIconSysName = "icon.sys";
constexpr const char* kIconName = "icon.icn";

// libmc's mcIcon. False when the title does not fit or has a character Shift-JIS lacks here.
bool encode_icon_sys(const IconStyle& style, std::span<u8, kIconSysBytes> out);

// The .icn file, into out (initialized here with `tag`). False for a vertex count that is not a
// multiple of 3 or over the limit, or a value outside 4.12's range.
bool encode_icon(const IconGenerator& generator, mem::Tag tag, Array<u8>& out);

namespace detail
{

// An ASCII character as the browser's full-width Shift-JIS (two bytes, lead first); 0 when none.
// Matches ps2sdk's strcpy_sjis for letters, digits and its punctuation table.
u16 ascii_to_sjis(char c);

} // namespace detail
} // namespace ember::sys::save
