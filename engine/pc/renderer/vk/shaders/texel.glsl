// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: texel.glsl
// Brief: Texels fetched and filtered as the GS does, shared by sprite.frag and static_mesh.frag
//        (#include, GL_GOOGLE_include_directive). The includer declares three samplers first:
//        rgba_texture (RGBA8), index_texture (R8_UINT) and palette (256 x 1 RGBA8).
//
// Texels are fetched, never sampled, so the address mode (repeat or clamp) and the filter apply as
// the GS applies them: an indexed texture looks each of its four texels up in its palette before
// the bilinear blend, as the GS filters after the CLUT. The values come back as stored: texels and
// palettes are in the GS scale (alpha 0x80 = 1.0), which each caller rescales as it needs.
// ================================================================================================

// A texel's coordinate in a `size` texture, repeated or clamped per axis.
ivec2 address_texel(ivec2 texel, ivec2 size, bvec2 clamped)
{
    // GLSL's % is undefined for negative operands: wrap with floor instead.
    const ivec2 repeated = texel - size * ivec2(floor(vec2(texel) / vec2(size)));
    const ivec2 kept = clamp(texel, ivec2(0), size - 1);
    return ivec2(clamped.x ? kept.x : repeated.x, clamped.y ? kept.y : repeated.y);
}

// One texel as stored (an indexed one through its palette).
vec4 fetch_texel(ivec2 texel, ivec2 size, bool indexed, bvec2 clamped)
{
    const ivec2 at = address_texel(texel, size, clamped);
    if (indexed)
    {
        const uint index = texelFetch(index_texture, at, 0).r;
        return texelFetch(palette, ivec2(int(index), 0), 0);
    }
    return texelFetch(rgba_texture, at, 0);
}

// The texture at `texel`, in texels with their centres at + 0.5: the nearest texel, or the
// bilinear blend of the four around it.
vec4 sample_texel(vec2 texel, ivec2 size, bool indexed, bool bilinear, bvec2 clamped)
{
    if (!bilinear)
    {
        return fetch_texel(ivec2(floor(texel)), size, indexed, clamped);
    }

    const vec2 base = texel - 0.5;
    const ivec2 corner = ivec2(floor(base));
    const vec2 f = base - floor(base);
    const vec4 top = mix(fetch_texel(corner, size, indexed, clamped),
                         fetch_texel(corner + ivec2(1, 0), size, indexed, clamped), f.x);
    const vec4 bottom = mix(fetch_texel(corner + ivec2(0, 1), size, indexed, clamped),
                            fetch_texel(corner + ivec2(1, 1), size, indexed, clamped), f.x);
    return mix(top, bottom, f.y);
}
