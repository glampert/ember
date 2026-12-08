// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: icon.cpp
// Brief: icon.sys and .icn encoders, and the default icon (icon.hpp).
//
// Derived from quake2-ps2: src/ps2/save/mc_icon.cpp (BuildIconSys, NewIconFile, BuildPlainIcon,
// the lights and colours). Every value is written byte by byte with fixed bit patterns for its
// floats, so both platforms write the same files (the EE rounds float literals differently).
// ================================================================================================

#include "ember/engine/sys/save/icon.hpp"

#include <cstring>

namespace ember::sys::save
{
namespace
{

constexpr u32 kIconMagic = 0x00010000u;
constexpr u32 kTextureUncompressed = 0x07u;
constexpr u32 kFloatOne = 0x3F800000u;
constexpr u32 kHeaderBytes = 20;
constexpr u32 kVertexBytes = 24;
constexpr u32 kAnimationBytes = 44;
constexpr u32 kTextureBytes = kIconTexels * 2;
constexpr f32 kFixedOne = 4096.0f; // 4.12
constexpr u8 kIconColorOne = 0x80;

// icon.sys (libmc's mcIcon).
constexpr u32 kSysTypeOffset = 4;
constexpr u32 kSysLineBreakOffset = 6;
constexpr u32 kSysTransparencyOffset = 12;
constexpr u32 kSysBackgroundOffset = 16;
constexpr u32 kSysLightDirectionOffset = 80;
constexpr u32 kSysLightColorOffset = 128;
constexpr u32 kSysAmbientOffset = 176;
constexpr u32 kSysTitleOffset = 192;
constexpr u32 kSysTitleBytes = 68;
constexpr u32 kSysViewOffset = 260;
constexpr u32 kSysCopyOffset = 324;
constexpr u32 kSysDeleteOffset = 388;
constexpr u32 kSysTransparency = 0x60;

// quake2-ps2's lights, as IEEE bit patterns: directions (0.5, 0.5, 0.5), (0, -0.4, -0.1),
// (-0.5, -0.5, 0.5); colours 0.3, 0.4, 0.5 grey; ambient 0.5.
constexpr u32 kHalf = 0x3F000000u;
constexpr u32 kMinusHalf = 0xBF000000u;
constexpr u32 kMinusPoint4 = 0xBECCCCCDu;
constexpr u32 kMinusPoint1 = 0xBDCCCCCDu;
constexpr u32 kPoint3 = 0x3E99999Au;
constexpr u32 kPoint4 = 0x3ECCCCCDu;
constexpr u32 kLightDirections[3][4] = { { kHalf, kHalf, kHalf, 0 },
                                         { 0, kMinusPoint4, kMinusPoint1, 0 },
                                         { kMinusHalf, kMinusHalf, kHalf, 0 } };
constexpr u32 kLightColors[3][4] = { { kPoint3, kPoint3, kPoint3, 0 },
                                     { kPoint4, kPoint4, kPoint4, 0 },
                                     { kHalf, kHalf, kHalf, 0 } };
constexpr u32 kAmbient[4] = { kHalf, kHalf, kHalf, 0 };

// The default icon: a square 3 wide and 3 tall, standing on Y = 0 (Y points down), facing -Z.
constexpr f32 kSquareHalf = 1.5f;
constexpr f32 kSquareHeight = 3.0f;
constexpr u32 kSquareVertices = 12;
constexpr Rgb555 kDefaultTexel = Rgb555::from_rgb(0xC0, 0x60, 0x20);

// ASCII punctuation as full-width Shift-JIS (lead byte first). ps2sdk's sjis.c table, plus ',',
// '^' and '~', which it lacks.
struct SjisPunctuation
{
    char ascii;
    u16 sjis;
};

constexpr SjisPunctuation kPunctuation[] = {
    { ' ', 0x8140 }, { '[', 0x816D },  { ']', 0x816E },  { '-', 0x817C }, { '.', 0x8144 }, { '+', 0x817B },
    { '*', 0x8196 }, { '/', 0x815E },  { '!', 0x8149 },  { '"', 0x8168 }, { '#', 0x8194 }, { '$', 0x8190 },
    { '%', 0x8193 }, { '&', 0x8195 },  { '\'', 0x8166 }, { '(', 0x8169 }, { ')', 0x816A }, { '=', 0x8181 },
    { '|', 0x8162 }, { '\\', 0x818F }, { '?', 0x8148 },  { '_', 0x8151 }, { '{', 0x816F }, { '}', 0x8170 },
    { '@', 0x8197 }, { ';', 0x8147 },  { ':', 0x8146 },  { '<', 0x8183 }, { '>', 0x8184 }, { '`', 0x814D },
    { ',', 0x8143 }, { '^', 0x814F },  { '~', 0x8160 },
};

void put_u16(u8* out, u16 value)
{
    out[0] = static_cast<u8>(value);
    out[1] = static_cast<u8>(value >> 8);
}

void put_u32(u8* out, u32 value)
{
    for (u32 i = 0; i < 4; ++i)
    {
        out[i] = static_cast<u8>(value >> (8 * i));
    }
}

void put_name(u8* out, const char* name)
{
    std::memcpy(out, name, std::strlen(name) + 1);
}

// Two bytes per character, lead byte first. False on a character with no full-width form.
bool put_sjis(const char* text, u8*& out)
{
    for (const char* c = text; *c != '\0'; ++c)
    {
        const u16 sjis = detail::ascii_to_sjis(*c);
        if (sjis == 0)
        {
            return false;
        }

        out[0] = static_cast<u8>(sjis >> 8);
        out[1] = static_cast<u8>(sjis);
        out += 2;
    }
    return true;
}

// 4.12 fixed point, truncated toward zero (exact: scaling by 4096 only moves the exponent).
bool to_fixed(f32 value, s16& out)
{
    const f32 scaled = value * kFixedOne;
    if (!(scaled > -32768.0f && scaled < 32768.0f))
    {
        return false;
    }

    out = static_cast<s16>(static_cast<s32>(scaled));
    return true;
}

// 0..255 to the icon's 0x80 = 1.0.
u8 to_icon_scale(u32 value, u32 one)
{
    return static_cast<u8>((value * kIconColorOne + one / 2) / one);
}

bool put_vertex(const IconVertex& vertex, u8* out)
{
    const f32 values[8] = { vertex.position.x, vertex.position.y, vertex.position.z, vertex.normal.x,
                            vertex.normal.y,   vertex.normal.z,   vertex.uv.x,       vertex.uv.y };
    s16 fixed[8] = {};
    for (u32 i = 0; i < 8; ++i)
    {
        if (!to_fixed(values[i], fixed[i]))
        {
            return false;
        }
    }

    put_u16(out + 0, static_cast<u16>(fixed[0]));
    put_u16(out + 2, static_cast<u16>(fixed[1]));
    put_u16(out + 4, static_cast<u16>(fixed[2]));
    put_u16(out + 6, 0); // w
    put_u16(out + 8, static_cast<u16>(fixed[3]));
    put_u16(out + 10, static_cast<u16>(fixed[4]));
    put_u16(out + 12, static_cast<u16>(fixed[5]));
    put_u16(out + 14, 0);
    put_u16(out + 16, static_cast<u16>(fixed[6]));
    put_u16(out + 18, static_cast<u16>(fixed[7]));
    out[20] = to_icon_scale(vertex.color.r, 0xFF);
    out[21] = to_icon_scale(vertex.color.g, 0xFF);
    out[22] = to_icon_scale(vertex.color.b, 0xFF);
    out[23] = to_icon_scale(vertex.color.a, kColorAlphaOpaque);
    return true;
}

IconVertex corner(f32 x, f32 y, f32 u, f32 v)
{
    IconVertex vertex;
    vertex.position = Vec3{ x, y, 0.0f };
    vertex.normal = Vec3{ 0.0f, 0.0f, -1.0f };
    vertex.uv = Vec2{ u, v };
    return vertex;
}

} // namespace

// ------------------------------------------------------------------------------------------------
// IconGenerator: the plain square

void IconGenerator::texture(std::span<Rgb555> texels) const
{
    for (Rgb555& texel : texels)
    {
        texel = kDefaultTexel;
    }
}

u32 IconGenerator::vertex_count() const
{
    return kSquareVertices;
}

void IconGenerator::vertices(std::span<IconVertex> out) const
{
    const IconVertex triangles[6] = {
        corner(-kSquareHalf, -kSquareHeight, 0.0f, 0.0f),
        corner(kSquareHalf, -kSquareHeight, 1.0f, 0.0f),
        corner(-kSquareHalf, 0.0f, 0.0f, 1.0f),
        corner(kSquareHalf, -kSquareHeight, 1.0f, 0.0f),
        corner(kSquareHalf, 0.0f, 1.0f, 1.0f),
        corner(-kSquareHalf, 0.0f, 0.0f, 1.0f),
    };

    // Each triangle, then the same one wound the other way.
    u32 next = 0;
    for (u32 triangle = 0; triangle < 2 && next + 6 <= out.size(); ++triangle)
    {
        const IconVertex& a = triangles[triangle * 3 + 0];
        const IconVertex& b = triangles[triangle * 3 + 1];
        const IconVertex& c = triangles[triangle * 3 + 2];
        out[next++] = a;
        out[next++] = b;
        out[next++] = c;
        out[next++] = a;
        out[next++] = c;
        out[next++] = b;
    }
}

// ------------------------------------------------------------------------------------------------
// Encoders

bool encode_icon_sys(const IconStyle& style, std::span<u8, kIconSysBytes> out)
{
    const char* line1 = style.title_line1 != nullptr ? style.title_line1 : "";
    const char* line2 = style.title_line2 != nullptr ? style.title_line2 : "";
    const usize line1_chars = std::strlen(line1);
    if (line1_chars + std::strlen(line2) > kMaxIconTitleChars)
    {
        return false;
    }

    std::memset(out.data(), 0, out.size());
    u8* const sys = out.data();
    std::memcpy(sys, "PS2D", 4);
    put_u16(sys + kSysTypeOffset, 0); // saved data
    put_u16(sys + kSysLineBreakOffset, static_cast<u16>(line1_chars * 2));
    put_u32(sys + kSysTransparencyOffset, kSysTransparency);

    for (u32 i = 0; i < 4; ++i)
    {
        u8* const corner_rgba = sys + kSysBackgroundOffset + i * 16;
        put_u32(corner_rgba + 0, style.background[i].r);
        put_u32(corner_rgba + 4, style.background[i].g);
        put_u32(corner_rgba + 8, style.background[i].b);
    }

    for (u32 light = 0; light < 3; ++light)
    {
        for (u32 i = 0; i < 4; ++i)
        {
            put_u32(sys + kSysLightDirectionOffset + light * 16 + i * 4, kLightDirections[light][i]);
            put_u32(sys + kSysLightColorOffset + light * 16 + i * 4, kLightColors[light][i]);
        }
    }
    for (u32 i = 0; i < 4; ++i)
    {
        put_u32(sys + kSysAmbientOffset + i * 4, kAmbient[i]);
    }

    // Both lines run together; nlOffset says where the second starts (a '\n' would not convert).
    u8* title = sys + kSysTitleOffset;
    if (!put_sjis(line1, title) || !put_sjis(line2, title))
    {
        return false;
    }
    static_assert(kMaxIconTitleChars * 2 + 2 <= kSysTitleBytes);

    put_name(sys + kSysViewOffset, kIconName);
    put_name(sys + kSysCopyOffset, kIconName);
    put_name(sys + kSysDeleteOffset, kIconName);
    return true;
}

bool encode_icon(const IconGenerator& generator, mem::Tag tag, Array<u8>& out)
{
    const u32 vertex_count = generator.vertex_count();
    if (vertex_count == 0 || vertex_count % 3 != 0 || vertex_count > kMaxIconVertices)
    {
        return false;
    }

    Array<IconVertex> vertices;
    Array<Rgb555> texels;
    if (!vertices.init(vertex_count, tag) || !texels.init(kIconTexels, tag))
    {
        return false;
    }
    vertices.resize(vertex_count);
    texels.resize(kIconTexels);
    generator.vertices({ vertices.data(), vertices.size() });
    generator.texture({ texels.data(), texels.size() });

    const u32 total = kHeaderBytes + vertex_count * kVertexBytes + kAnimationBytes + kTextureBytes;
    if (!out.is_initialized() && !out.init(total, tag))
    {
        return false;
    }
    if (out.capacity() < total)
    {
        return false;
    }
    out.resize(total);
    u8* cursor = out.data();

    put_u32(cursor + 0, kIconMagic);
    put_u32(cursor + 4, 1); // shapes
    put_u32(cursor + 8, kTextureUncompressed);
    put_u32(cursor + 12, kFloatOne);
    put_u32(cursor + 16, vertex_count);
    cursor += kHeaderBytes;

    for (const IconVertex& vertex : vertices)
    {
        if (!put_vertex(vertex, cursor))
        {
            out.clear();
            return false;
        }
        cursor += kVertexBytes;
    }

    // A still: one frame of one key.
    put_u32(cursor + 0, 1);         // tag
    put_u32(cursor + 4, 1);         // frame length
    put_u32(cursor + 8, kFloatOne); // speed
    put_u32(cursor + 12, 0);        // play offset
    put_u32(cursor + 16, 1);        // frames
    put_u32(cursor + 20, 0);        // shape
    put_u32(cursor + 24, 1);        // keys
    put_u32(cursor + 28, 1);
    put_u32(cursor + 32, 0);
    put_u32(cursor + 36, kFloatOne); // key time
    put_u32(cursor + 40, kFloatOne); // key value
    cursor += kAnimationBytes;

    for (const Rgb555 texel : texels)
    {
        put_u16(cursor, texel.bits);
        cursor += 2;
    }

    return true;
}

namespace detail
{

u16 ascii_to_sjis(char c)
{
    for (const SjisPunctuation& entry : kPunctuation)
    {
        if (entry.ascii == c)
        {
            return entry.sjis;
        }
    }

    // ps2sdk's strcpy_sjis: lead 0x82, trail ascii + 0x1F (+1 past '`', skipping 0x7F).
    const bool digit = c >= '0' && c <= '9';
    const bool upper = c >= 'A' && c <= 'Z';
    const bool lower = c >= 'a' && c <= 'z';
    if (!digit && !upper && !lower)
    {
        return 0;
    }

    const u32 trail = static_cast<u32>(c) + 0x1Fu + (lower ? 1u : 0u);
    return static_cast<u16>(0x8200u | trail);
}

} // namespace detail

} // namespace ember::sys::save
