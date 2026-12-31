// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: texture_asset.cpp
// Brief: The `.etex` loader (texture_asset.hpp).
// ================================================================================================

#include "ember/engine/renderer/texture_asset.hpp"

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

    // A palette of 256 colours whatever the format uses: Indexed4 reads the first 16.
    PaletteId palette;
    if (is_indexed(format))
    {
        PaletteColor colors[kPaletteColors] = {};
        for (u32 i = 0; i < header.palette_colors; ++i)
        {
            colors[i] = { file.palette[i * 4], file.palette[i * 4 + 1], file.palette[i * 4 + 2],
                          file.palette[i * 4 + 3] };
        }

        palette = renderer.create_palette(colors);
        if (!palette.is_valid()) [[unlikely]]
        {
            return nullptr; // logged by the renderer
        }
    }

    const CookedTextureDesc desc{ format, header.width, header.height, header.blocks,
                                  file.levels, file.rects, file.upload };

    const TextureId texture = renderer.create_cooked_texture(desc);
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

} // namespace

EMBER_COLD_FN void register_asset_loaders(assets::AssetManager& manager, Renderer& renderer)
{
    // The cooked files are the textures' EE copies: the PS2 uploads from them.
    manager.register_loader(assets::AssetType::Texture,
                            { assets::kTextureMagic, assets::kTextureVersion, mem::Tag::Textures, load_texture,
                              unload_texture, &renderer });
}

} // namespace ember::renderer
