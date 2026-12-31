// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: render_assets.cpp
// Brief: The `.etex`, `.emat` and `.edis` loaders (render_assets.hpp).
// ================================================================================================

#include "ember/engine/renderer/render_assets.hpp"

#include "ember/engine/assets/file_header.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/mem.hpp"

namespace ember::renderer
{

namespace
{

EMBER_COLD_FN TextureFormat to_texture_format(assets::TexelFormat format)
{
    switch (format)
    {
    case assets::TexelFormat::Rgba32: return TextureFormat::Rgba32;
    case assets::TexelFormat::Indexed8: return TextureFormat::Indexed8;
    case assets::TexelFormat::Indexed4: return TextureFormat::Indexed4;
    case assets::TexelFormat::Rgba5551: return TextureFormat::Rgba5551;
    }
    return TextureFormat::Rgba32;
}

EMBER_COLD_FN void* load_texture(const assets::LoadContext& context)
{
    Renderer& renderer = *static_cast<Renderer*>(context.user);

    assets::TextureFile file;
    const assets::TextureFileCheck check = assets::parse_texture_file(context.file, file);
    if (check != assets::TextureFileCheck::Ok) [[unlikely]]
    {
        log::error(log::Channel::Assets, "texture %016llx refused: %s", context.id.value,
                   assets::texture_file_check_name(check));
        return nullptr;
    }

    const assets::TextureHeader& header = *file.header;
    const TextureFormat format = to_texture_format(header.format);

    // The cooked CLUT is a palette slot's words (Indexed4 reads its first 16 colours).
    PaletteId palette;
    if (is_indexed(format))
    {
        palette = renderer.create_cooked_palette(file.clut.first<kPaletteColors>());
        if (!palette.is_valid()) [[unlikely]]
        {
            return nullptr; // logged by the renderer
        }
    }

    const TextureId texture = renderer.create_cooked_texture(cooked_texture_desc(file));
    if (!texture.is_valid()) [[unlikely]]
    {
        renderer.destroy_palette(palette);
        return nullptr; // logged by the renderer
    }

    TextureAsset* const asset = mem::create<TextureAsset>(mem::Tag::Assets);
    asset->texture = texture;
    asset->palette = palette;
    asset->format = format;
    asset->width = header.width;
    asset->height = header.height;
    asset->levels = header.levels;
    asset->file = file;

    // Its fallback stays resident with it (an id no package holds is logged, and left out).
    if ((header.file.flags & assets::kTextureHasFallback) != 0)
    {
        asset->fallback = context.manager->request<TextureAsset>(header.fallback);
    }

    return asset;
}

EMBER_COLD_FN void unload_texture(void* object, const assets::UnloadContext& context)
{
    Renderer& renderer = *static_cast<Renderer*>(context.user);
    TextureAsset* const asset = static_cast<TextureAsset*>(object);

    context.manager->release(asset->fallback);
    renderer.destroy_texture(asset->texture);
    renderer.destroy_palette(asset->palette);
    mem::destroy(asset);
}

EMBER_COLD_FN void* load_material(const assets::LoadContext& context)
{
    Renderer& renderer = *static_cast<Renderer*>(context.user);

    assets::MaterialFile file;
    const assets::SurfaceFileCheck check =
        assets::parse_material_file(context.file, assets::kVerifyPayloadHashes, file);
    if (check != assets::SurfaceFileCheck::Ok) [[unlikely]]
    {
        log::error(log::Channel::Assets, "material %016llx refused: %s", context.id.value,
                   assets::surface_file_check_name(check));
        return nullptr;
    }

    const PaletteId palette = renderer.create_cooked_palette(file.color.clut.first<kPaletteColors>());
    const TextureId color = renderer.create_cooked_texture(cooked_texture_desc(file.color));
    const TextureId normal = renderer.create_cooked_texture(cooked_texture_desc(file.normal));
    if (!palette.is_valid() || !color.is_valid() || !normal.is_valid()) [[unlikely]]
    {
        renderer.destroy_texture(normal); // each logged by the renderer
        renderer.destroy_texture(color);
        renderer.destroy_palette(palette);
        return nullptr;
    }

    MaterialAsset* const asset = mem::create<MaterialAsset>(mem::Tag::Assets);
    asset->width = file.header->width;
    asset->height = file.header->height;
    asset->color = color;
    asset->color_palette = palette;
    asset->normal = normal;
    asset->normals = file.normals;
    asset->file = file;
    return asset;
}

EMBER_COLD_FN void unload_material(void* object, const assets::UnloadContext& context)
{
    Renderer& renderer = *static_cast<Renderer*>(context.user);
    MaterialAsset* const asset = static_cast<MaterialAsset*>(object);

    renderer.destroy_texture(asset->normal);
    renderer.destroy_texture(asset->color);
    renderer.destroy_palette(asset->color_palette);
    mem::destroy(asset);
}

// A level's points as DisplacementImage reads them: the same four s16 lanes.
static_assert(sizeof(assets::DisplacementFilePoint) == sizeof(DisplacementPoint) &&
                  alignof(assets::DisplacementFilePoint) == alignof(DisplacementPoint),
              "a file's points are read as DisplacementPoints");

EMBER_COLD_FN void* load_displacement(const assets::LoadContext& context)
{
    Renderer& renderer = *static_cast<Renderer*>(context.user);

    assets::DisplacementFile file;
    const assets::SurfaceFileCheck check =
        assets::parse_displacement_file(context.file, assets::kVerifyPayloadHashes, file);
    if (check != assets::SurfaceFileCheck::Ok) [[unlikely]]
    {
        log::error(log::Channel::Assets, "displacement %016llx refused: %s", context.id.value,
                   assets::surface_file_check_name(check));
        return nullptr;
    }

    const TextureId relief = renderer.create_cooked_texture(cooked_texture_desc(file.relief));
    if (!relief.is_valid()) [[unlikely]]
    {
        return nullptr; // logged by the renderer
    }

    DisplacementAsset* const asset = mem::create<DisplacementAsset>(mem::Tag::Assets);
    const assets::DisplacementHeader& header = *file.header;
    asset->image.size = header.size;
    asset->image.gradient_scale = header.gradient_scale;
    asset->image.depth = header.depth;
    for (u32 l = 0; l < kDisplacementLevels; ++l)
    {
        asset->image.levels[l] = { static_cast<const DisplacementPoint*>(
                                       static_cast<const void*>(file.levels[l].data())),
                                   file.levels[l].size() };
    }
    asset->image.relief_normals = file.relief_normals.data();
    asset->image.relief_normal_count = static_cast<u16>(file.relief_normals.size());
    asset->relief = relief;
    asset->file = file;
    return asset;
}

EMBER_COLD_FN void unload_displacement(void* object, const assets::UnloadContext& context)
{
    Renderer& renderer = *static_cast<Renderer*>(context.user);
    DisplacementAsset* const asset = static_cast<DisplacementAsset*>(object);

    renderer.destroy_texture(asset->relief);
    mem::destroy(asset);
}

} // namespace

CookedTextureDesc cooked_texture_desc(const assets::TextureFile& file)
{
    const assets::TextureHeader& header = *file.header;
    return { to_texture_format(header.format),
             header.width,
             header.height,
             header.blocks,
             file.levels,
             file.rects,
             file.upload };
}

EMBER_COLD_FN void register_asset_loaders(assets::AssetManager& manager, Renderer& renderer)
{
    // The cooked files are the textures' EE copies, which the PS2 uploads from, and the
    // displacements' points, which its frames REF.
    manager.register_loader(assets::AssetType::Texture,
                            { assets::kTextureMagic, assets::kTextureVersion, mem::Tag::Textures, load_texture,
                              unload_texture, &renderer });
    manager.register_loader(assets::AssetType::Material,
                            { assets::kMaterialMagic, assets::kMaterialVersion, mem::Tag::Textures, load_material,
                              unload_material, &renderer });
    manager.register_loader(assets::AssetType::Displacement,
                            { assets::kDisplacementMagic, assets::kDisplacementVersion, mem::Tag::Textures,
                              load_displacement, unload_displacement, &renderer });
}

} // namespace ember::renderer
