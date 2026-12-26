// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: asset_id.hpp
// Brief: AssetIds from asset paths (D-67), as the cooker makes them (ember-formats' asset_id.rs):
//        FNV-1a 64 of the path relative to the asset root, `\` read as `/`, ASCII letters
//        lowercased. constexpr, so a game names an asset by its path at compile time:
//
//   constexpr assets::AssetId kBricks = assets::asset_id("textures/bricks.png");
//
// A path that could name its asset two ways (empty, absolute, `C:`, an empty, `.` or `..`
// component, a trailing `/`) gives kNoAsset: the cooker refuses the same paths, so no cooked asset
// has that ID. The EE has no 64-bit multiply, so a run-time call pays a libgcc call a byte: hash
// paths at compile time or at load, not per frame.
// ================================================================================================
#pragma once

#include "ember/engine/assets/formats/generated/common.hpp"
#include "ember/engine/hash.hpp"

#include <string_view>

namespace ember::assets
{

// No asset (an invalid path's ID).
constexpr AssetId kNoAsset{ 0 };

constexpr bool operator<(AssetId a, AssetId b)
{
    return a.value < b.value;
}

namespace detail
{

// The byte the hash takes: `\` as `/`, A-Z as a-z, the rest unchanged (UTF-8 passes through).
constexpr u8 asset_path_byte(char c)
{
    const u8 byte = static_cast<u8>(c);

    if (byte == '\\')
    {
        return '/';
    }

    if (byte >= 'A' && byte <= 'Z')
    {
        return static_cast<u8>(byte + ('a' - 'A'));
    }

    return byte;
}

} // namespace detail

// True when `path` names its asset one way (the rules asset_id.rs's check_asset_path applies).
constexpr bool valid_asset_path(std::string_view path)
{
    if (path.empty())
    {
        return false;
    }

    usize component_start = 0;

    for (usize i = 0; i <= path.size(); ++i)
    {
        const bool at_end = i == path.size();
        const u8 byte = at_end ? '/' : detail::asset_path_byte(path[i]);

        if (byte == ':')
        {
            return false; // a drive (`C:`) or a device (`host:`): not relative to the asset root
        }

        if (byte != '/')
        {
            continue;
        }

        const std::string_view component = path.substr(component_start, i - component_start);

        if (component.empty() || component == "." || component == "..")
        {
            return false; // also a leading `/` (an empty first component) and a trailing one
        }

        component_start = i + 1;
    }

    return true;
}

// The ID of the asset at `path` (relative to the asset root), or kNoAsset for an invalid path.
constexpr AssetId asset_id(std::string_view path)
{
    if (!valid_asset_path(path))
    {
        return kNoAsset;
    }

    u64 hash = kFnv1a64Basis;

    for (const char c : path)
    {
        hash = fnv1a64_byte(hash, detail::asset_path_byte(c));
    }

    return AssetId{ hash };
}

} // namespace ember::assets
