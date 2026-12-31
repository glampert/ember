// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: asset_manager_tests.cpp
// Brief: The asset manager on the packages the build cooks for the tests
//        (engine/tests/data/assets/): loads, gathered reads and inflating, both modes, references,
//        failures, mount order and unmounting. Each test has a loader and a manager of its own,
//        shut down before the runner's ledger check.
// ================================================================================================

#include "ember/engine/assets/asset_id.hpp"
#include "ember/engine/assets/asset_manager.hpp"
#include "ember/engine/assets/formats/generated/raw.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/test/test.hpp"

#include <span>
#include <string_view>

using namespace ember;
using namespace ember::assets;

namespace
{

constexpr const char* kPackageA = "data/packages/ember-unit-tests/a.epk";
constexpr const char* kPackageB = "data/packages/ember-unit-tests/b.epk";

constexpr AssetId kConfig = asset_id("config.json");
constexpr AssetId kPattern = asset_id("pattern.bin");
constexpr AssetId kBytes = asset_id("bytes.bin");

struct Fixture
{
    sys::fs::AsyncReader reader;
    AssetManager manager;

    bool init(const Config& config = {})
    {
        return reader.init(16, 4) && manager.init(config, reader) && manager.mount(kPackageA);
    }

    ~Fixture()
    {
        manager.shutdown();
        reader.shutdown();
    }
};

// Streaming updates until nothing is left to do. The main thread sleeps between them: on the EE
// there is no time slicing, and a spinning main thread would keep the loader from ever running.
bool stream_until_idle(AssetManager& manager)
{
    for (u32 i = 0; i < 20000 && manager.busy(); ++i)
    {
        manager.update();
        sys::sleep_us(500);
    }
    return !manager.busy();
}

bool pattern_ok(const BlobAsset& blob)
{
    if (blob.bytes.size() != 12000)
    {
        return false;
    }
    for (usize i = 0; i < blob.bytes.size(); ++i)
    {
        if (blob.bytes[i] != static_cast<u8>("ember"[i % 6]))
        {
            return false;
        }
    }
    return true;
}

} // namespace

EMBER_TEST(AssetManager, LoadsJsonAndBlobs)
{
    Fixture fixture;
    EMBER_REQUIRE(fixture.init());
    AssetManager& manager = fixture.manager;

    Asset<JsonAsset> config = manager.request<JsonAsset>(kConfig);
    Asset<BlobAsset> pattern = manager.request<BlobAsset>(kPattern);
    Asset<BlobAsset> bytes = manager.request<BlobAsset>(kBytes);
    EMBER_REQUIRE(config.valid() && pattern.valid() && bytes.valid());
    EMBER_CHECK(manager.state(config) == State::Queued);
    EMBER_CHECK(manager.get(config) == nullptr);

    manager.wait_all();
    EMBER_CHECK(!manager.busy());

    const JsonAsset* const json = manager.get(config);
    EMBER_REQUIRE(json != nullptr);
    EMBER_CHECK(json->document.root()["name"].as_string() == std::string_view{ "a" });
    EMBER_CHECK_EQ(json->document.root()["answer"].as_u32(0), 42u);

    const BlobAsset* const pattern_blob = manager.get(pattern);
    EMBER_REQUIRE(pattern_blob != nullptr);
    EMBER_CHECK(pattern_ok(*pattern_blob));

    const BlobAsset* const bytes_blob = manager.get(bytes);
    EMBER_REQUIRE(bytes_blob != nullptr);
    EMBER_REQUIRE(bytes_blob->bytes.size() == 256);
    for (u32 i = 0; i < 256; ++i)
    {
        EMBER_CHECK_EQ(bytes_blob->bytes[i], static_cast<u8>(i));
    }

    // The three sit next to each other: one gathered read; the pattern was inflated.
    const AssetManagerStats& stats = manager.stats();
    EMBER_CHECK_EQ(stats.gathered_reads, 1u);
    EMBER_CHECK_EQ(stats.gathered_entries, 3u);
    EMBER_CHECK_EQ(stats.plain_reads, 0u);
    EMBER_CHECK_EQ(stats.inflated_bytes, 12016ull);
    EMBER_CHECK_EQ(stats.resident, 3u);
    EMBER_CHECK_EQ(stats.failures, 0u);

    manager.release(config);
    manager.release(pattern);
    manager.release(bytes);
    EMBER_CHECK(!config.valid());
    EMBER_CHECK_EQ(manager.stats().resident, 0u);
}

EMBER_TEST(AssetManager, StreamsUnderABudget)
{
    Fixture fixture;
    Config config;
    config.inflate_budget_us = 1; // an inflate step at most an update
    EMBER_REQUIRE(fixture.init(config));
    AssetManager& manager = fixture.manager;

    Asset<BlobAsset> bytes = manager.request<BlobAsset>(kBytes); // alone: a plain read
    EMBER_REQUIRE(stream_until_idle(manager));
    EMBER_CHECK(manager.state(bytes) == State::Resident);

    Asset<BlobAsset> pattern = manager.request<BlobAsset>(kPattern);
    EMBER_REQUIRE(stream_until_idle(manager));
    const BlobAsset* const blob = manager.get(pattern);
    EMBER_REQUIRE(blob != nullptr);
    EMBER_CHECK(pattern_ok(*blob));
    EMBER_CHECK_EQ(manager.stats().plain_reads, 2u);

    manager.release(bytes);
    manager.release(pattern);
}

EMBER_TEST(AssetManager, BlockingAtFenceFinishesInOneUpdate)
{
    Fixture fixture;
    EMBER_REQUIRE(fixture.init());
    AssetManager& manager = fixture.manager;
    manager.set_mode(Mode::BlockingAtFence);

    Asset<BlobAsset> pattern = manager.request<BlobAsset>(kPattern);
    manager.update();
    EMBER_CHECK(manager.state(pattern) == State::Resident);
    EMBER_CHECK(!manager.busy());

    manager.release(pattern);
}

EMBER_TEST(AssetManager, SharesOneRecordAnId)
{
    Fixture fixture;
    EMBER_REQUIRE(fixture.init());
    AssetManager& manager = fixture.manager;

    Asset<BlobAsset> first = manager.request<BlobAsset>(kBytes);
    Asset<BlobAsset> second = manager.request<BlobAsset>(kBytes, sys::fs::Priority::High);
    EMBER_CHECK(first.handle == second.handle);
    EMBER_CHECK_EQ(manager.stats().requests, 1u);

    manager.wait_all();
    manager.release(first);
    EMBER_CHECK(manager.state(second) == State::Resident); // one reference left
    EMBER_CHECK(manager.state(kBytes) == State::Resident);

    manager.release(second);
    EMBER_CHECK(manager.state(kBytes) == State::Unloaded);

    // Releasing an invalid or released handle does nothing.
    manager.release(second);
}

EMBER_TEST(AssetManager, ReleasesArraysAndSpans)
{
    Fixture fixture;
    EMBER_REQUIRE(fixture.init());
    AssetManager& manager = fixture.manager;

    // The last one stays invalid: it is skipped.
    Asset<BlobAsset> blobs[3];
    blobs[0] = manager.request<BlobAsset>(kPattern);
    blobs[1] = manager.request<BlobAsset>(kBytes);
    manager.wait_all();
    EMBER_CHECK_EQ(manager.stats().resident, 2u);

    // Part of the array, as a span of dynamic extent.
    manager.release(std::span{ blobs }.subspan(1));
    EMBER_CHECK(blobs[0].valid());
    EMBER_CHECK(!blobs[1].valid());
    EMBER_CHECK(manager.state(kPattern) == State::Resident);
    EMBER_CHECK(manager.state(kBytes) == State::Unloaded);

    // The whole array, its released ones included.
    manager.release(blobs);
    EMBER_CHECK(!blobs[0].valid());
    EMBER_CHECK(manager.state(kPattern) == State::Unloaded);
    EMBER_CHECK_EQ(manager.stats().resident, 0u);
}

EMBER_TEST(AssetManager, ReleasedWhileLoadingIsFreedWhenItLands)
{
    Fixture fixture;
    EMBER_REQUIRE(fixture.init());
    AssetManager& manager = fixture.manager;

    Asset<BlobAsset> pattern = manager.request<BlobAsset>(kPattern);
    manager.update(); // the read starts
    manager.release(pattern);

    EMBER_CHECK(stream_until_idle(manager));
    EMBER_CHECK(manager.state(kPattern) == State::Unloaded);
    EMBER_CHECK_EQ(manager.stats().resident, 0u);
}

EMBER_TEST(AssetManager, RefusesBadRequests)
{
    Fixture fixture;
    EMBER_REQUIRE(fixture.init());
    AssetManager& manager = fixture.manager;

    // An id no package holds, and an entry of another type than asked.
    Asset<BlobAsset> missing = manager.request<BlobAsset>(asset_id("missing.bin"));
    Asset<JsonAsset> wrong_type = manager.request<JsonAsset>(kBytes);
    EMBER_CHECK(!missing.valid());
    EMBER_CHECK(!wrong_type.valid());
    EMBER_CHECK(manager.state(missing) == State::Unloaded);
    EMBER_CHECK(manager.get(missing) == nullptr);

    // Asked as two types: the second request is refused, the first keeps its reference.
    Asset<BlobAsset> bytes = manager.request<BlobAsset>(kBytes);
    EMBER_CHECK(bytes.valid());
    EMBER_CHECK(!manager.request<JsonAsset>(kBytes).valid());
    manager.release(bytes);
}

EMBER_TEST(AssetManager, ALoaderThatRefusesFails)
{
    Fixture fixture;
    EMBER_REQUIRE(fixture.init());
    AssetManager& manager = fixture.manager;

    manager.register_loader(AssetType::Blob, { kBlobMagic, kBlobVersion, mem::Tag::Assets,
                                               [](const LoadContext&) -> void* { return nullptr; },
                                               [](void*, const UnloadContext&) {} });

    Asset<BlobAsset> bytes = manager.request<BlobAsset>(kBytes);
    manager.wait_all();
    EMBER_CHECK(manager.state(bytes) == State::Failed);
    EMBER_CHECK(manager.get(bytes) == nullptr);
    EMBER_CHECK_EQ(manager.stats().failures, 1u);

    // A loader for another version of the format refuses every file: their headers disagree.
    manager.register_loader(AssetType::Json, { kJsonMagic, static_cast<u16>(kJsonVersion + 1), mem::Tag::Assets,
                                               [](const LoadContext&) -> void* { return nullptr; },
                                               [](void*, const UnloadContext&) {} });
    Asset<JsonAsset> config = manager.request<JsonAsset>(kConfig);
    manager.wait_all();
    EMBER_CHECK(manager.state(config) == State::Failed);

    manager.release(bytes);
    manager.release(config);
}

EMBER_TEST(AssetManager, TheNewestMountWins)
{
    Fixture fixture;
    EMBER_REQUIRE(fixture.init());
    AssetManager& manager = fixture.manager;
    EMBER_REQUIRE(manager.mount(kPackageB));
    EMBER_CHECK(!manager.mount(kPackageB)); // once

    Asset<JsonAsset> config = manager.request<JsonAsset>(kConfig);
    manager.wait_all();
    const JsonAsset* const json = manager.get(config);
    EMBER_REQUIRE(json != nullptr);
    EMBER_CHECK(json->document.root()["name"].as_string() == std::string_view{ "b" });

    // b's asset is referenced: b stays; a has none and goes.
    EMBER_CHECK(!manager.unmount(kPackageB));
    EMBER_CHECK(manager.unmount(kPackageA));
    EMBER_CHECK(!manager.unmount(kPackageA)); // no longer mounted

    manager.release(config);
    EMBER_CHECK(manager.unmount(kPackageB));
}

EMBER_TEST(AssetManager, ShutdownFreesWhatWasNotReleased)
{
    Fixture fixture;
    EMBER_REQUIRE(fixture.init());

    // Left referenced, one loaded and one still queued: shutdown frees both (with a warning).
    fixture.manager.request<BlobAsset>(kBytes);
    fixture.manager.wait_all();
    fixture.manager.request<BlobAsset>(kPattern);
    fixture.manager.shutdown();
    EMBER_CHECK(!fixture.manager.initialized());
}
