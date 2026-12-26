// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: asset_id_tests.cpp
// Brief: AssetIds against the vectors ember-formats' asset_id.rs checks (VECTORS), so the engine
//        and the cooker agree on every asset's ID, and the paths both sides refuse.
// ================================================================================================

#include "ember/engine/assets/asset_id.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;
using namespace ember::assets;

// Compile-time evaluation is the point: games name assets this way.
static_assert(asset_id("textures/bricks.png").value == 0xC5CB0FB0884CB3F9ull);
static_assert(asset_id("") == kNoAsset);

EMBER_TEST(AssetId, MatchesTheCookersVectors)
{
    // asset_id.rs's VECTORS: keep the two lists the same.
    EMBER_CHECK_EQ(asset_id("textures/bricks.png").value, 0xC5CB0FB0884CB3F9ull);
    EMBER_CHECK_EQ(asset_id("Textures\\Bricks.PNG").value, 0xC5CB0FB0884CB3F9ull);
    EMBER_CHECK_EQ(asset_id("levels/graybox/graybox.gltf").value, 0x2C855DAD83705415ull);
    EMBER_CHECK_EQ(asset_id("a").value, 0xAF63DC4C8601EC8Cull);
}

EMBER_TEST(AssetId, SpellingsOfOnePathShareAnId)
{
    EMBER_CHECK(asset_id("A\\B.Png") == asset_id("a/b.png"));

    // Only ASCII letters fold: UTF-8 bytes are hashed as they are, as the cooker does.
    EMBER_CHECK(asset_id("Caf\xC3\xA9/x") == asset_id("caf\xC3\xA9/x"));
    EMBER_CHECK(asset_id("\xC3\x89") != asset_id("\xC3\xA9"));
}

EMBER_TEST(AssetId, RefusesPathsWithTwoSpellings)
{
    const char* const refused[] = { "",      "/a/b",   "\\a", "c:/a", "C:\\a", "host:a", "./a",
                                    "a/./b", "a/../b", "..",  "a//b", "a/",    "a\\\\b" };

    for (const char* path : refused)
    {
        EMBER_CHECK(!valid_asset_path(path));
        EMBER_CHECK(asset_id(path) == kNoAsset);
    }

    EMBER_CHECK(valid_asset_path("a"));
    EMBER_CHECK(valid_asset_path("a.b/c..d/.e"));
}

EMBER_TEST(AssetId, OrdersByValue)
{
    EMBER_CHECK(AssetId{ 1 } < AssetId{ 2 });
    EMBER_CHECK(!(AssetId{ 2 } < AssetId{ 2 }));
}
