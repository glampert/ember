// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: texture_asset.hpp
// Brief: Cooked textures as assets (streaming.md §2, D-69): an `.etex` entry loaded into a
//        renderer texture with its mips and, for the indexed formats, a palette. game::run
//        registers the loader once the renderer and the asset manager are up.
//
//   m_bricks = assets().request<renderer::TextureAsset>(assets::asset_id("walls/bricks.png"));
//   assets().wait_all();
//   if (const renderer::TextureAsset* bricks = assets().get(m_bricks)) {
//       pass.texture = bricks->texture; pass.palette = bricks->palette; ... }
//   assets().release(m_bricks); // in shutdown(): the texture and palette go with it
//
// A texture with a fallback (its levels of 32 x 32 and below, cooked as `<path>#fallback`)
// requests it, and keeps it resident while it is: M9's streaming draws with it while the texture
// is missing.
// ================================================================================================
#pragma once

#include "ember/engine/assets/asset_manager.hpp"
#include "ember/engine/assets/texture_file.hpp"
#include "ember/engine/renderer/renderer.hpp"

namespace ember::renderer
{

struct TextureAsset
{
    TextureId texture;
    PaletteId palette; // the indexed formats' (Indexed4: its first 16 colours); else invalid
    TextureFormat format = TextureFormat::Rgba32;
    u16 width = 0;
    u16 height = 0;
    u8 levels = 1;
    assets::Asset<TextureAsset> fallback; // requested when the texture has one
    assets::TextureFile file;             // the cooked file, in place (the PS2's EE copy)
};

// The renderer's asset loaders (textures), for `manager`, building through `renderer`; both must
// outlive the loaded assets (game::run shuts the manager down first).
void register_asset_loaders(assets::AssetManager& manager, Renderer& renderer);

} // namespace ember::renderer

namespace ember::assets
{

template<>
struct AssetTraits<renderer::TextureAsset>
{
    static constexpr AssetType kType = AssetType::Texture;
};

} // namespace ember::assets
