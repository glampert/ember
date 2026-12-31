// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: texture_file.hpp
// Brief: An `.etex` read in place (streaming.md §1, D-69): its header, palette, upload rectangles
//        and their words checked against each other, so a renderer can upload and sample it
//        without checking anything again. Host-safe: both platforms' texture loaders use it.
//
//   assets::TextureFile texture;
//   const assets::TextureFileCheck check = assets::parse_texture_file(file, texture);
//   if (check != assets::TextureFileCheck::Ok) { ... texture_file_check_name(check) ... }
//
// The FileHeader (magic, version, payload hash) is checked first, by the asset manager
// (file_header.hpp); this checks what the format itself promises.
// ================================================================================================
#pragma once

#include "ember/engine/assets/formats/generated/texture.hpp"
#include "ember/engine/mem/tag.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::assets
{

struct TextureFile
{
    const TextureHeader* header = nullptr;
    std::span<const u32> clut; // an indexed texture's 256 PSMCT32 words in CSM1 order (GS alpha)
    std::span<const TextureLevel> levels;
    std::span<const TextureRect> rects;
    std::span<const u8> upload; // 16-byte aligned: the rects' PSMCT32 words
};

enum class TextureFileCheck : u8
{
    Ok,
    TooSmall,     // shorter than a TextureHeader, or not 8-aligned
    BadFormat,    // no such TexelFormat
    BadSize,      // a side that is not a power of two from 1 to 1024
    BadLevels,    // a level count, size or buffer width the format does not allow
    BadPalette,   // a palette size that does not go with the format (or its kTextureNoPalette flag)
    BadSection,   // the palette, the rects or the upload outside the file, or misaligned
    BadRect,      // a rect outside its page, the image or the upload
    BadCoverage,  // the rects do not cover the image's blocks once each
    LevelOutside, // a level reaches past the image's blocks
};

const char* texture_file_check_name(TextureFileCheck check);

// Reads `file` (the whole cooked file) into `out`, which points into it.
TextureFileCheck parse_texture_file(std::span<const u8> file, TextureFile& out);

// Level `level`'s texels as an IMAGE transfer carries them (gs_swizzle.hpp's linear layout: PSMT8 a
// byte, PSMT4 two a byte, PSMCT16 two bytes, PSMCT32 four), from the memory image the rects make
// (a scratch of the image's size, allocated under `tag`). False when `out` is too small. Load
// time and tests: the PC's texture upload, material-test's check.
bool decode_texture_level(const TextureFile& file, u32 level, std::span<u8> out, mem::Tag tag);

} // namespace ember::assets
