// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: document_tests.cpp
// Brief: json::Document: lookups and fallbacks, iteration, exact arena sizing, a too-small arena,
//        and a document that outlives its source text.
// ================================================================================================

#include "ember/engine/tests/unit/json/json_test_support.hpp"

#include "ember/engine/mem/linear_arena.hpp"
#include "ember/engine/test/test.hpp"

using namespace ember;
using json_tests::ExactText;

namespace
{

constexpr std::string_view kConfig = R"({
    "window": { "title": "Ember é", "width": 640, "height": 448, "fullscreen": false },
    "scale": 1.5,
    "id": 18446744073709551615,
    "layers": ["sky", "world", "ui"],
    "empty": {},
    "nothing": null,
    "twice": 1,
    "twice": 2
})";

} // namespace

EMBER_TEST(JsonDocument, Lookups)
{
    mem::LinearArena arena;
    EMBER_REQUIRE(arena.init(json::Document::required_bytes(kConfig), mem::Tag::Tests));

    json::Document document;
    EMBER_REQUIRE(document.parse(kConfig, &arena));
    const json::Value& root = document.root();

    EMBER_CHECK(root.is_object());
    EMBER_CHECK_EQ(root.size(), 8u);
    EMBER_CHECK(root["window"]["title"].as_string() == "Ember \xC3\xA9"); // unescaped
    EMBER_CHECK_EQ(root["window"]["width"].as_u32(0), 640u);
    EMBER_CHECK_EQ(root["window"]["height"].as_s32(0), 448);
    EMBER_CHECK_EQ(root["window"]["fullscreen"].as_bool(true), false);
    EMBER_CHECK_EQ(root["scale"].as_f32(0.0f), 1.5f);
    EMBER_CHECK_EQ(root["id"].as_u64(0), 18446744073709551615ull);
    EMBER_CHECK(root["id"].text() == "18446744073709551615");
    EMBER_CHECK(root["nothing"].is_null());
    EMBER_CHECK(root["empty"].is_object() && root["empty"].size() == 0);
    EMBER_CHECK_EQ(root["twice"].as_s32(0), 1); // the first of duplicate keys

    // Missing keys chain to the null value; wrong types give the fallback.
    EMBER_CHECK(root["missing"].is_null());
    EMBER_CHECK_EQ(root["missing"]["deeper"]["still"].as_u32(7), 7u);
    EMBER_CHECK_EQ(root["window"]["title"].as_u32(9), 9u);
    EMBER_CHECK_EQ(root["scale"].as_s32(-1), -1); // 1.5 is not an integer
    EMBER_CHECK(root["window"]["width"].as_string("none") == "none");
    EMBER_CHECK(root["layers"]["sky"].is_null()); // arrays have no keys
    EMBER_CHECK(root["scale"][0u].is_null());

    // Arrays by index and by iteration; objects keep their order and keys.
    const json::Value& layers = root["layers"];
    EMBER_CHECK_EQ(layers.size(), 3u);
    EMBER_CHECK(layers[1u].as_string() == "world");
    EMBER_CHECK(layers[3u].is_null());

    const char* const kLayers[] = { "sky", "world", "ui" };
    u32 index = 0;
    for (const json::Value& layer : layers)
    {
        EMBER_CHECK(layer.as_string() == kLayers[index++]);
        EMBER_CHECK(layer.key().empty());
    }
    EMBER_CHECK_EQ(index, 3u);

    const char* const kKeys[] = { "title", "width", "height", "fullscreen" };
    index = 0;
    for (const json::Value& member : root["window"])
    {
        EMBER_CHECK(member.key() == kKeys[index++]);
    }
    EMBER_CHECK_EQ(index, 4u);

    arena.shutdown();
}

EMBER_TEST(JsonDocument, ArenaSizing)
{
    const std::string_view texts[] = { kConfig, "1", "\"\"", "[]", R"({"":""})", R"(["a\nb", "cé", 1e5, true])" };

    for (const std::string_view text : texts)
    {
        const usize bytes = json::Document::required_bytes(text);
        mem::LinearArena arena;
        EMBER_REQUIRE(arena.init(bytes > 0 ? bytes : 1, mem::Tag::Tests));

        json::Document document;
        EMBER_CHECK(document.parse(text, &arena));
        EMBER_CHECK_EQ(arena.used(), bytes); // exactly what was predicted
        arena.shutdown();
    }
}

EMBER_TEST(JsonDocument, ArenaTooSmall)
{
    const usize bytes = json::Document::required_bytes(kConfig);

    for (const usize capacity : { usize{ 8 }, bytes / 2, bytes - 1 })
    {
        mem::LinearArena arena;
        EMBER_REQUIRE(arena.init(capacity, mem::Tag::Tests));

        json::Document document;
        EMBER_CHECK(!document.parse(kConfig, &arena));
        EMBER_CHECK(document.error().message != nullptr);
        EMBER_CHECK(document.root().is_null());
        arena.shutdown();
    }
}

EMBER_TEST(JsonDocument, OutlivesItsSource)
{
    mem::LinearArena arena;
    EMBER_REQUIRE(arena.init(json::Document::required_bytes(kConfig), mem::Tag::Tests));
    json::Document document;

    {
        ExactText source{ kConfig };
        EMBER_REQUIRE(document.parse(source.view(), &arena));
        std::memset(source.data(), 'x', kConfig.size()); // then freed with `source`
    }

    EMBER_CHECK(document.root()["window"]["title"].as_string() == "Ember \xC3\xA9");
    EMBER_CHECK(document.root()["layers"][2u].as_string() == "ui");
    EMBER_CHECK_EQ(document.root()["scale"].as_f32(0.0f), 1.5f);
    arena.shutdown();
}

EMBER_TEST(JsonDocument, Errors)
{
    const std::string_view text = "{\n  \"a\": [1, 2,]\n}";
    mem::LinearArena arena;
    EMBER_REQUIRE(arena.init(256, mem::Tag::Tests));

    json::Document document;
    EMBER_CHECK(!document.parse(text, &arena));
    EMBER_CHECK_EQ(document.error().line, 2u);
    EMBER_CHECK_EQ(document.error().column, 14u); // the ']' after the trailing comma
    EMBER_CHECK(document.root().is_null());

    // The same text with the option.
    json::Options options;
    options.allow_trailing_commas = true;
    arena.reset();
    EMBER_CHECK(document.parse(text, &arena, options));
    EMBER_CHECK_EQ(document.root()["a"].size(), 2u);
    arena.shutdown();
}
