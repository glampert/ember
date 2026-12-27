// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: main.cpp
// Brief: asset-test: a package cooked at build time (asset-test.package.json, ember_add_package),
//        mounted, read through the engine's loader and checked (M4 A2, D-68).
//
//   ember-run run build/ps2-debug/bin/asset-test.elf -- --verify [--blocking]
//   build/pc-debug/bin/asset-test --verify
//
//   --verify     checks every asset once loaded, logs "asset-test: PASS|FAIL" and exits (1 on a
//                failure). Without it the screen turns green or red and stays.
//   --blocking   loads in Mode::BlockingAtFence (as a --smoketest run does).
//
// The package holds config.json (the blobs' sizes and FNV-1a 32 hashes, worked out apart from
// the engine and the cooker), the debug font's licence and BDF (text: deflated, so inflated over
// several updates) and a bump-cube JPEG (already compressed: stored as it is, over a megabyte).
// All four are requested together in init: the first three sit next to each other in the package
// and are read as one gathered read, the JPEG on its own.
// ================================================================================================

#include "ember/engine/assets/asset_id.hpp"
#include "ember/engine/game/game.hpp"
#include "ember/engine/hash.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/sys/cmdline.hpp"

using namespace ember;

namespace
{

constexpr const char* kPackage = "data/packages/asset-test/asset-test.epk";
constexpr assets::AssetId kConfig = assets::asset_id("samples/asset-test/config.json");

constexpr u32 kBlobs = 3;
constexpr const char* kBlobPaths[kBlobs] = {
    "assets/fonts/terminus/OFL.TXT",
    "assets/fonts/terminus/ter-u16b.bdf",
    "samples/bump-cube/assets/Bricks113A/Bricks113A_1K-JPG_Color.jpg",
};

// Long enough for a PCSX2 run from host: to load a megabyte and a half many times over.
constexpr u32 kTimeoutFrames = 600;

enum class Outcome : u8
{
    Loading,
    Passed,
    Failed,
};

class AssetTest final : public game::Game
{
public:
    game::Config config() const override
    {
        game::Config config;
        config.title = "Ember: asset-test";
        config.assets.enabled = true;
        return config;
    }

    bool init() override
    {
        m_verify = sys::cmdline::has_flag("--verify");
        if (sys::cmdline::has_flag("--blocking"))
        {
            assets().set_mode(assets::Mode::BlockingAtFence);
        }

        if (!assets().mount(kPackage))
        {
            return false;
        }

        m_config = assets().request<assets::JsonAsset>(kConfig, sys::fs::Priority::High);
        for (u32 i = 0; i < kBlobs; ++i)
        {
            m_blobs[i] = assets().request<assets::BlobAsset>(assets::asset_id(kBlobPaths[i]));
        }

        return m_config.valid();
    }

    void update(const game::FrameInfo& frame) override
    {
        if (m_outcome != Outcome::Loading)
        {
            return;
        }

        if (assets().busy())
        {
            if (frame.index >= kTimeoutFrames)
            {
                finish(false, "still loading after the time allowed");
            }
            return;
        }

        finish(check(), nullptr);
    }

    void render(renderer::Renderer& renderer) override
    {
        const Color loading = Color::opaque(0x30, 0x30, 0x30);
        const Color passed = Color::opaque(0x10, 0x90, 0x10);
        const Color failed = Color::opaque(0xC0, 0x10, 0x10);
        renderer.set_clear_color(m_outcome == Outcome::Loading  ? loading
                                 : m_outcome == Outcome::Passed ? passed
                                                                : failed);
    }

    void shutdown() override
    {
        assets().release(m_config);
        for (assets::Asset<assets::BlobAsset>& blob : m_blobs)
        {
            assets().release(blob);
        }
        assets().unmount(kPackage);
    }

private:
    // Every blob against config.json, and the reads the manager made.
    bool check()
    {
        const assets::JsonAsset* const json = assets().get(m_config);
        if (json == nullptr)
        {
            log::error(log::Channel::Game, "asset-test: config.json is %s",
                       assets::state_name(assets().state(m_config)));
            return false;
        }

        const json::Value& listed = json->document.root()["blobs"];
        if (listed.size() != kBlobs)
        {
            log::error(log::Channel::Game, "asset-test: config.json lists %u blobs, not %u", listed.size(), kBlobs);
            return false;
        }

        bool ok = true;
        u32 index = 0;

        for (const json::Value& entry : listed)
        {
            const std::string_view path = entry["path"].as_string();
            const assets::BlobAsset* const blob = assets().get(m_blobs[index]);

            if (assets::asset_id(path) != assets::asset_id(kBlobPaths[index]))
            {
                log::error(log::Channel::Game, "asset-test: config.json's blob %u is not %s", index, kBlobPaths[index]);
                ok = false;
            }
            else if (blob == nullptr)
            {
                log::error(log::Channel::Game, "asset-test: %s is %s", kBlobPaths[index],
                           assets::state_name(assets().state(m_blobs[index])));
                ok = false;
            }
            else
            {
                const u32 bytes = static_cast<u32>(blob->bytes.size());
                const u32 hash = fnv1a32_bytes(blob->bytes.data(), blob->bytes.size());
                const u32 expected_bytes = entry["bytes"].as_u32(0);
                const u32 expected_hash = entry["fnv1a32"].as_u32(0);
                const bool match = bytes == expected_bytes && hash == expected_hash;

                log::info(log::Channel::Game, "asset-test: %s: %u bytes, fnv1a32 %08x%s", kBlobPaths[index], bytes,
                          hash, match ? "" : " (MISMATCH)");
                if (!match)
                {
                    log::error(log::Channel::Game, "asset-test: %s should be %u bytes, fnv1a32 %08x", kBlobPaths[index],
                               expected_bytes, expected_hash);
                    ok = false;
                }
            }

            ++index;
        }

        const assets::AssetManagerStats& stats = assets().stats();
        log::info(log::Channel::Game,
                  "asset-test: %u requests, %u plain reads, %u gathered reads of %u entries, %llu bytes inflated, "
                  "%u failures",
                  stats.requests, stats.plain_reads, stats.gathered_reads, stats.gathered_entries,
                  static_cast<unsigned long long>(stats.inflated_bytes), stats.failures);

        if (stats.gathered_reads != 1 || stats.gathered_entries != 3 || stats.plain_reads != 1)
        {
            log::error(log::Channel::Game, "asset-test: expected one gathered read of 3 entries and one plain read");
            ok = false;
        }

        if (stats.inflated_bytes == 0)
        {
            log::error(log::Channel::Game, "asset-test: nothing was inflated (the font should be deflated)");
            ok = false;
        }

        return ok;
    }

    void finish(bool passed, const char* why)
    {
        m_outcome = passed ? Outcome::Passed : Outcome::Failed;
        if (why != nullptr)
        {
            log::error(log::Channel::Game, "asset-test: %s", why);
        }
        log::info(log::Channel::Game, "asset-test: %s", passed ? "PASS" : "FAIL");

        if (m_verify)
        {
            request_quit(passed ? 0 : 1);
        }
    }

    assets::Asset<assets::JsonAsset> m_config;
    assets::Asset<assets::BlobAsset> m_blobs[kBlobs];
    Outcome m_outcome = Outcome::Loading;
    bool m_verify = false;
};

} // namespace

EMBER_IMPL_GAME_MAIN(AssetTest);
