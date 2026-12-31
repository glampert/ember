// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: render_assets.hpp
// Brief: The renderer's cooked assets (streaming.md §2, D-69, D-71), loaded into its objects:
//        textures (`.etex`: a texture with its mips and, indexed, a palette), bump materials
//        (`.emat`: a colour map with its palette and a normal-index map with its normals) and
//        displacement maps (`.edis`: points at four levels, a relief map and its normals). game::run
//        registers the loaders once the renderer and the asset manager are up.
//
//   m_bricks = assets().request<renderer::TextureAsset>(assets::asset_id("walls/bricks.png"));
//   m_paving = assets().request<renderer::MaterialAsset>(assets::asset_id("paving.emat"));
//   assets().wait_all();
//   if (const renderer::TextureAsset* bricks = assets().get(m_bricks)) {
//       pass.texture = bricks->texture; pass.palette = bricks->palette; ... }
//   assets().release(m_bricks); // in shutdown(): the textures and palettes go with them
//
// A texture with a fallback (its levels of 32 x 32 and below, cooked as `<path>#fallback`)
// requests it, and keeps it resident while it is: M9's streaming draws with it while the texture
// is missing. What the assets point at (normals, points, the cooked images) lies in their cooked
// files, which the manager keeps for their lifetime.
// ================================================================================================
#pragma once

#include "ember/engine/assets/asset_manager.hpp"
#include "ember/engine/assets/surface_files.hpp"
#include "ember/engine/assets/texture_file.hpp"
#include "ember/engine/renderer/displacement_image.hpp"
#include "ember/engine/renderer/renderer.hpp"

#include <span>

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

// A bump material (D-64, D-65): both maps Indexed8 and width x height, level 0 only.
struct MaterialAsset
{
    u16 width = 0;
    u16 height = 0;
    TextureId color;
    PaletteId color_palette;
    // The normal map: an index a texel into `normals`, unit tangent-space normals (NormalGL: +x
    // along u, +y up the image, +z out), which the game lights into a palette of its own.
    TextureId normal;
    std::span<const Vec3> normals;
    assets::MaterialFile file;
};

// A displacement map (D-66): `image` for create_displaced_surface (its points and the relief's
// normals in place), and the relief as an Indexed8 texture the game lights through a palette.
struct DisplacementAsset
{
    DisplacementImage image;
    TextureId relief;
    assets::DisplacementFile file;
};

// The renderer's asset loaders (textures, materials, displacements), for `manager`, building
// through `renderer`; both must outlive the loaded assets (game::run shuts the manager down first).
void register_asset_loaders(assets::AssetManager& manager, Renderer& renderer);

// A cooked texture's description for Renderer::create_cooked_texture, from its file.
CookedTextureDesc cooked_texture_desc(const assets::TextureFile& file);

} // namespace ember::renderer

namespace ember::assets
{

template<>
struct AssetTraits<renderer::TextureAsset>
{
    static constexpr AssetType kType = AssetType::Texture;
};

template<>
struct AssetTraits<renderer::MaterialAsset>
{
    static constexpr AssetType kType = AssetType::Material;
};

template<>
struct AssetTraits<renderer::DisplacementAsset>
{
    static constexpr AssetType kType = AssetType::Displacement;
};

} // namespace ember::assets
