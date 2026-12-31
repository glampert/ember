// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: surface_files.hpp
// Brief: `.emat` materials and `.edis` displacement maps read in place (streaming.md §1, D-71):
//        their headers, normals and points checked, and each embedded `.etex` checked as its own
//        cooked file (its FileHeader, then texture_file.hpp's checks, then what the surface needs
//        of it: Indexed8, one level, the surface's size; a CLUT for a material's colour map, none
//        for the index maps a game lights). Host-safe: both platforms' loaders use it.
//
// The outer file's FileHeader is the asset manager's to check (file_header.hpp).
// ================================================================================================
#pragma once

#include "ember/engine/assets/formats/generated/displacement.hpp"
#include "ember/engine/assets/formats/generated/material.hpp"
#include "ember/engine/assets/texture_file.hpp"
#include "ember/engine/math/types.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::assets
{

enum class SurfaceFileCheck : u8
{
    Ok,
    TooSmall,      // shorter than its header, or not 8-aligned
    BadSize,       // a side that is not a power of two from 8 to 1024
    BadNormals,    // more than 256 normals, or outside the file, or misaligned
    BadLevels,     // a displacement level outside the file, misaligned, or of the wrong size
    BadMap,        // an embedded .etex outside the file or misaligned
    BadMapHeader,  // an embedded .etex's FileHeader (magic, version, size, hash) is wrong
    BadMapFile,    // an embedded .etex fails texture_file.hpp's checks
    BadMapShape,   // an embedded .etex that is not Indexed8, one level, the surface's size
    BadMapPalette, // a CLUT where none goes, or none where one does
};

const char* surface_file_check_name(SurfaceFileCheck check);

// An index map's points are in place: a material's normals, a displacement's points.
static_assert(sizeof(Vec3) == 12 && alignof(Vec3) == 4, "a file's normals are read as Vec3s");

struct MaterialFile
{
    const MaterialHeader* header = nullptr;
    std::span<const Vec3> normals;
    TextureFile color;  // Indexed8 with its CLUT
    TextureFile normal; // Indexed8, kTextureNoPalette
};

// A displacement point as a level holds it: s16 height, gradient u, gradient v, 0 (V4_16).
struct DisplacementFilePoint
{
    s16 lanes[4];
};

struct DisplacementFile
{
    const DisplacementHeader* header = nullptr;
    std::span<const DisplacementFilePoint> levels[kDisplacementFileLevels]; // 16-byte aligned
    std::span<const Vec3> relief_normals;
    TextureFile relief; // Indexed8, kTextureNoPalette
};

// Reads `file` (the whole cooked file) into `out`, which points into it. `verify_hashes`: the
// embedded maps' payload hashes too (file_header.hpp's kVerifyPayloadHashes).
SurfaceFileCheck parse_material_file(std::span<const u8> file, bool verify_hashes, MaterialFile& out);
SurfaceFileCheck parse_displacement_file(std::span<const u8> file, bool verify_hashes, DisplacementFile& out);

// The points a displacement level of `quads` quads a patch side holds (renderer/displacement_image.hpp:
// 8 x 8 patches, each its (quads + 1)^2 points padded to whole qwords).
constexpr u32 displacement_file_level_points(u32 quads)
{
    return 64u * (((quads + 1u) * (quads + 1u) + 1u) & ~1u);
}

} // namespace ember::assets
