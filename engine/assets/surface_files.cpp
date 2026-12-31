// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: surface_files.cpp
// Brief: The `.emat` and `.edis` checks (surface_files.hpp).
// ================================================================================================

#include "ember/engine/assets/surface_files.hpp"

#include "ember/engine/assets/file_header.hpp"
#include "ember/engine/bits.hpp"

namespace ember::assets
{

namespace
{

constexpr u32 kMaxNormals = 256;

bool is_surface_size(u32 size)
{
    return is_power_of_two(size) && size >= 8 && size <= 1024;
}

// A section of `bytes` at `offset` lies in a file of `size` (u64: no u32 sum wraps).
bool inside(u32 offset, u64 bytes, usize size)
{
    return static_cast<u64>(offset) + bytes <= static_cast<u64>(size);
}

template<typename T>
const T& header_of(std::span<const u8> file)
{
    return *static_cast<const T*>(static_cast<const void*>(file.data()));
}

bool normals_at(std::span<const u8> file, u32 offset, u32 count, std::span<const Vec3>& out)
{
    if (count > kMaxNormals || offset % alignof(Vec3) != 0 ||
        !inside(offset, static_cast<u64>(count) * 12u, file.size())) [[unlikely]]
    {
        return false;
    }

    out = { static_cast<const Vec3*>(static_cast<const void*>(file.data() + offset)), count };
    return true;
}

// An embedded index map: its own cooked file, then the shape a surface needs of it.
SurfaceFileCheck index_map_at(std::span<const u8> file, u32 offset, u32 bytes, u32 width, u32 height, bool with_palette,
                              bool verify_hashes, TextureFile& out)
{
    if (offset % 16 != 0 || !inside(offset, bytes, file.size())) [[unlikely]]
    {
        return SurfaceFileCheck::BadMap;
    }

    const std::span<const u8> map = file.subspan(offset, bytes);
    FileHeader found;
    if (check_header(map, kTextureMagic, kTextureVersion, verify_hashes, found) != HeaderCheck::Ok) [[unlikely]]
    {
        return SurfaceFileCheck::BadMapHeader;
    }

    if (parse_texture_file(map, out) != TextureFileCheck::Ok) [[unlikely]]
    {
        return SurfaceFileCheck::BadMapFile;
    }

    const TextureHeader& header = *out.header;
    if (header.format != TexelFormat::Indexed8 || header.levels != 1 || header.width != width ||
        header.height != height) [[unlikely]]
    {
        return SurfaceFileCheck::BadMapShape;
    }

    if (out.clut.empty() == with_palette) [[unlikely]]
    {
        return SurfaceFileCheck::BadMapPalette;
    }

    return SurfaceFileCheck::Ok;
}

} // namespace

const char* surface_file_check_name(SurfaceFileCheck check)
{
    switch (check)
    {
    case SurfaceFileCheck::Ok: return "Ok";
    case SurfaceFileCheck::TooSmall: return "TooSmall";
    case SurfaceFileCheck::BadSize: return "BadSize";
    case SurfaceFileCheck::BadNormals: return "BadNormals";
    case SurfaceFileCheck::BadLevels: return "BadLevels";
    case SurfaceFileCheck::BadMap: return "BadMap";
    case SurfaceFileCheck::BadMapHeader: return "BadMapHeader";
    case SurfaceFileCheck::BadMapFile: return "BadMapFile";
    case SurfaceFileCheck::BadMapShape: return "BadMapShape";
    case SurfaceFileCheck::BadMapPalette: return "BadMapPalette";
    }
    return "?";
}

SurfaceFileCheck parse_material_file(std::span<const u8> file, bool verify_hashes, MaterialFile& out)
{
    out = {};

    if (file.size() < sizeof(MaterialHeader) || (reinterpret_cast<usize>(file.data()) & (kFileAlignment - 1)) != 0)
        [[unlikely]]
    {
        return SurfaceFileCheck::TooSmall;
    }

    const MaterialHeader& header = header_of<MaterialHeader>(file);
    if (!is_surface_size(header.width) || !is_surface_size(header.height)) [[unlikely]]
    {
        return SurfaceFileCheck::BadSize;
    }

    MaterialFile material;
    if (!normals_at(file, header.normals_offset, header.normal_count, material.normals)) [[unlikely]]
    {
        return SurfaceFileCheck::BadNormals;
    }

    SurfaceFileCheck check = index_map_at(file, header.color_offset, header.color_bytes, header.width, header.height,
                                          true, verify_hashes, material.color);
    if (check == SurfaceFileCheck::Ok)
    {
        check = index_map_at(file, header.normal_offset, header.normal_bytes, header.width, header.height, false,
                             verify_hashes, material.normal);
    }
    if (check != SurfaceFileCheck::Ok) [[unlikely]]
    {
        return check;
    }

    material.header = &header;
    out = material;
    return SurfaceFileCheck::Ok;
}

SurfaceFileCheck parse_displacement_file(std::span<const u8> file, bool verify_hashes, DisplacementFile& out)
{
    out = {};

    if (file.size() < sizeof(DisplacementHeader) || (reinterpret_cast<usize>(file.data()) & (kFileAlignment - 1)) != 0)
        [[unlikely]]
    {
        return SurfaceFileCheck::TooSmall;
    }

    const DisplacementHeader& header = header_of<DisplacementHeader>(file);
    if (!is_surface_size(header.size)) [[unlikely]]
    {
        return SurfaceFileCheck::BadSize;
    }

    // Level l has 1 << l quads a patch side; its points are DMA'd where they lie: 16-byte aligned.
    DisplacementFile displacement;
    for (u32 l = 0; l < kDisplacementFileLevels; ++l)
    {
        const u32 offset = header.level_offset[l];
        const u32 points = header.level_points[l];
        if (points != displacement_file_level_points(1u << l) || offset % 16 != 0 ||
            !inside(offset, static_cast<u64>(points) * sizeof(DisplacementFilePoint), file.size())) [[unlikely]]
        {
            return SurfaceFileCheck::BadLevels;
        }
        displacement.levels[l] = {
            static_cast<const DisplacementFilePoint*>(static_cast<const void*>(file.data() + offset)), points
        };
    }

    if (!normals_at(file, header.relief_normals_offset, header.relief_normal_count, displacement.relief_normals))
        [[unlikely]]
    {
        return SurfaceFileCheck::BadNormals;
    }

    const SurfaceFileCheck check = index_map_at(file, header.relief_offset, header.relief_bytes, header.size,
                                                header.size, false, verify_hashes, displacement.relief);
    if (check != SurfaceFileCheck::Ok) [[unlikely]]
    {
        return check;
    }

    displacement.header = &header;
    out = displacement;
    return SurfaceFileCheck::Ok;
}

} // namespace ember::assets
