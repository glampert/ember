// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: captured_files.hpp
// Brief: Cooked files as the asset tests read them: a manager with a test loader that copies each
//        entry of a type it is given (16-byte aligned), so a file format's parser is tested on what
//        ember-cook wrote without a renderer.
//
//   test_fixtures::CapturedPackage package;
//   EMBER_REQUIRE(package.init("data/packages/ember-unit-tests/textures.epk"));
//   assets::Asset<test_fixtures::Captured<AssetType::Texture>> asset;
//   const auto* file = package.load(asset_id("probe.png"), asset);   // file->file(): the bytes
// ================================================================================================
#pragma once

#include "ember/engine/assets/asset_manager.hpp"
#include "ember/engine/assets/formats/generated/displacement.hpp"
#include "ember/engine/assets/formats/generated/material.hpp"
#include "ember/engine/assets/formats/generated/texture.hpp"
#include "ember/engine/mem/mem.hpp"

#include <cstring>
#include <span>

namespace ember::test_fixtures
{

// A cooked file of type `kType`, copied by the test loader.
template<assets::AssetType kType>
struct Captured
{
    mem::UniquePtr<u8[]> bytes;
    usize size = 0;

    std::span<const u8> file() const { return { bytes.get(), size }; }
    std::span<u8> mutable_file() { return { bytes.get(), size }; }

    // A copy of the file to damage.
    Captured copy() const
    {
        Captured out;
        out.bytes = mem::make_unique<u8[]>(mem::Tag::Assets, size, mem::Alignment::Align16);
        out.size = size;
        std::memcpy(out.bytes.get(), bytes.get(), size);
        return out;
    }
};

namespace detail
{

template<assets::AssetType kType>
void* capture_file(const assets::LoadContext& context)
{
    Captured<kType>* const captured = mem::create<Captured<kType>>(mem::Tag::Assets);
    captured->bytes = mem::make_unique<u8[]>(mem::Tag::Assets, context.file.size(), mem::Alignment::Align16);
    captured->size = context.file.size();
    std::memcpy(captured->bytes.get(), context.file.data(), context.file.size());
    return captured;
}

template<assets::AssetType kType>
void release_file(void* object, const assets::UnloadContext&)
{
    mem::destroy(static_cast<Captured<kType>*>(object));
}

// The magic and version a type's files carry.
constexpr u32 magic_of(assets::AssetType type)
{
    return type == assets::AssetType::Texture    ? assets::kTextureMagic
           : type == assets::AssetType::Material ? assets::kMaterialMagic
                                                 : assets::kDisplacementMagic;
}

constexpr u16 version_of(assets::AssetType type)
{
    return type == assets::AssetType::Texture    ? assets::kTextureVersion
           : type == assets::AssetType::Material ? assets::kMaterialVersion
                                                 : assets::kDisplacementVersion;
}

template<assets::AssetType kType>
void register_capture(assets::AssetManager& manager)
{
    manager.register_loader(
        kType, { magic_of(kType), version_of(kType), mem::Tag::Assets, capture_file<kType>, release_file<kType> });
}

} // namespace detail

// A loader and a manager of the test's own, with a package mounted and the file types captured
// (Texture, Material, Displacement), BlockingAtFence. Shut down before the runner's ledger check.
struct CapturedPackage
{
    sys::fs::AsyncReader reader;
    assets::AssetManager manager;

    bool init(const char* package)
    {
        if (!reader.init(16, 4) || !manager.init({}, reader) || !manager.mount(package))
        {
            return false;
        }
        detail::register_capture<assets::AssetType::Texture>(manager);
        detail::register_capture<assets::AssetType::Material>(manager);
        detail::register_capture<assets::AssetType::Displacement>(manager);
        manager.set_mode(assets::Mode::BlockingAtFence);
        return true;
    }

    // The file of `id`, held by `out` until released (null when it does not load).
    template<assets::AssetType kType>
    const Captured<kType>* load(assets::AssetId id, assets::Asset<Captured<kType>>& out)
    {
        out = manager.request<Captured<kType>>(id);
        manager.wait_all();
        return manager.get(out);
    }

    ~CapturedPackage()
    {
        manager.shutdown();
        reader.shutdown();
    }
};

} // namespace ember::test_fixtures

namespace ember::assets
{

template<AssetType kFileType>
struct AssetTraits<test_fixtures::Captured<kFileType>>
{
    static constexpr AssetType kType = kFileType;
};

} // namespace ember::assets
