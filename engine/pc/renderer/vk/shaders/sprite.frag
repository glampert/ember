// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: sprite.frag
// Brief: A canvas sprite as the GS draws one (renderer::Canvas::sprite and rect, and the splash).
//
// The texel a pixel samples follows the GS: the sprite's first pixel samples its first texel's
// centre (UV + 0.5), and each pixel on steps by uv.size / rect.size. Texels are fetched, never
// sampled, so the address mode (repeat or clamp) and the filter apply as the GS applies them: an
// indexed texture looks each of its four texels up in its palette before the bilinear blend, as the
// GS filters after the CLUT. Texels and palettes are in the GS scale (alpha 0x80 = 1.0, D-61): their
// alpha is rescaled to UNORM here. MODULATE multiplies by the sprite's colour (1.0 = identity).
// ================================================================================================
#version 450

layout(set = 0, binding = 0) uniform sampler2D rgba_texture;
layout(set = 0, binding = 1) uniform usampler2D index_texture;
layout(set = 0, binding = 2) uniform sampler2D palette;

layout(push_constant) uniform Constants
{
    vec4 rect;
    vec4 uv;
    vec4 color;
    vec2 pixel_to_ndc;
    vec2 texture_size;
    ivec4 mode;
} constants;

layout(location = 0) out vec4 out_color;

// A texel's coordinate in the texture: repeated or clamped.
ivec2 address(ivec2 texel)
{
    const ivec2 size = ivec2(constants.texture_size);
    // GLSL's % is undefined for negative operands: wrap with floor instead.
    const ivec2 repeated = texel - size * ivec2(floor(vec2(texel) / vec2(size)));
    const ivec2 clamped = clamp(texel, ivec2(0), size - 1);
    return ivec2(constants.mode.z != 0 ? clamped.x : repeated.x, constants.mode.w != 0 ? clamped.y : repeated.y);
}

// One texel, its alpha from the GS scale to UNORM.
vec4 fetch(ivec2 texel)
{
    const ivec2 at = address(texel);
    vec4 value;
    if (constants.mode.x == 2)
    {
        const uint index = texelFetch(index_texture, at, 0).r;
        value = texelFetch(palette, ivec2(int(index), 0), 0);
    }
    else
    {
        value = texelFetch(rgba_texture, at, 0);
    }
    value.a = value.a * (255.0 / 128.0);
    return value;
}

void main()
{
    if (constants.mode.x == 0)
    {
        out_color = constants.color;
        return;
    }

    // The pixel's offset in the sprite (its centre is + 0.5), to the texel coordinate the GS gives
    // it: the first pixel at the first texel's centre.
    const vec2 pixel = gl_FragCoord.xy - 0.5 - constants.rect.xy;
    const vec2 texel = constants.uv.xy + 0.5 + pixel * (constants.uv.zw / constants.rect.zw);

    vec4 texture_color;
    if (constants.mode.y == 0)
    {
        texture_color = fetch(ivec2(floor(texel)));
    }
    else
    {
        const vec2 base = texel - 0.5;
        const ivec2 corner = ivec2(floor(base));
        const vec2 f = base - floor(base);
        const vec4 top = mix(fetch(corner), fetch(corner + ivec2(1, 0)), f.x);
        const vec4 bottom = mix(fetch(corner + ivec2(0, 1)), fetch(corner + ivec2(1, 1)), f.x);
        texture_color = mix(top, bottom, f.y);
    }

    out_color = texture_color * constants.color;
}
