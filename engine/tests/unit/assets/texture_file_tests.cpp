// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: texture_file_tests.cpp
// Brief: `.etex` files as ember-cook cooks them (engine/tests/data/assets/textures.package.json),
//        read through assets::parse_texture_file: every format, levels, palettes, rects and the
//        fallback; then each check reached by one damaged field of a copy.
// ================================================================================================

#include "ember/engine/assets/asset_id.hpp"
#include "ember/engine/assets/asset_manager.hpp"
#include "ember/engine/assets/decode/gs_swizzle.hpp"
#include "ember/engine/assets/texture_file.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/test/test.hpp"

#include <cstring>

using namespace ember;
using namespace ember::assets;

namespace
{

constexpr const char* kTexturePackage = "data/packages/ember-unit-tests/textures.epk";

constexpr AssetId kProbe = asset_id("probe.png");
constexpr AssetId kProbeFallback = asset_id("probe.png#fallback");
constexpr AssetId kNibbles = asset_id("nibbles.png");
constexpr AssetId kCells = asset_id("cells.png");
constexpr AssetId kGlass = asset_id("glass.png");

// A cooked file kept by the test's loader: the loader copies what it is given.
struct Captured
{
    mem::UniquePtr<u8[]> bytes;
    usize size = 0;

    std::span<const u8> file() const { return { bytes.get(), size }; }
    std::span<u8> mutable_file() { return { bytes.get(), size }; }
};

void* capture_file(const LoadContext& context)
{
    Captured* const captured = mem::create<Captured>(mem::Tag::Assets);
    captured->bytes = mem::make_unique<u8[]>(mem::Tag::Assets, context.file.size(), mem::Alignment::Align16);
    captured->size = context.file.size();
    std::memcpy(captured->bytes.get(), context.file.data(), context.file.size());
    return captured;
}

void release_file(void* object, const UnloadContext&)
{
    mem::destroy(static_cast<Captured*>(object));
}

struct Fixture
{
    sys::fs::AsyncReader reader;
    AssetManager manager;

    bool init()
    {
        if (!reader.init(16, 4) || !manager.init({}, reader) || !manager.mount(kTexturePackage))
        {
            return false;
        }
        manager.register_loader(AssetType::Texture,
                                { kTextureMagic, kTextureVersion, mem::Tag::Assets, capture_file, release_file });
        manager.set_mode(Mode::BlockingAtFence);
        return true;
    }

    ~Fixture()
    {
        manager.shutdown();
        reader.shutdown();
    }
};

} // namespace

namespace ember::assets
{

template<>
struct AssetTraits<Captured>
{
    static constexpr AssetType kType = AssetType::Texture;
};

} // namespace ember::assets

namespace
{

// The file of `id` through `fixture`'s manager, held by `out` until released.
const Captured* load_file(Fixture& fixture, AssetId id, Asset<Captured>& out)
{
    out = fixture.manager.request<Captured>(id);
    fixture.manager.wait_all();
    return fixture.manager.get(out);
}

u32 rect_blocks(const TextureFile& file)
{
    u32 blocks = 0;
    for (const TextureRect& rect : file.rects)
    {
        blocks += static_cast<u32>(rect.width) * rect.height / 64u;
    }
    return blocks;
}

TextureHeader& header_of(std::span<u8> file)
{
    return *static_cast<TextureHeader*>(static_cast<void*>(file.data()));
}

TextureRect& rect_of(std::span<u8> file, u32 i)
{
    return static_cast<TextureRect*>(static_cast<void*>(file.data() + header_of(file).rect_offset))[i];
}

} // namespace

EMBER_TEST(Etex, ParsesTheCookedTextures)
{
    Fixture fixture;
    EMBER_REQUIRE(fixture.init());

    Asset<Captured> assets[5];
    const Captured* probe = load_file(fixture, kProbe, assets[0]);
    const Captured* fallback = load_file(fixture, kProbeFallback, assets[1]);
    const Captured* nibbles = load_file(fixture, kNibbles, assets[2]);
    const Captured* cells = load_file(fixture, kCells, assets[3]);
    const Captured* glass = load_file(fixture, kGlass, assets[4]);
    EMBER_REQUIRE(probe != nullptr && fallback != nullptr && nibbles != nullptr && cells != nullptr &&
                  glass != nullptr);

    // The probe: Indexed8 64 x 64 down to 8 x 8, a palette of opaque colours, and a fallback.
    TextureFile file;
    EMBER_REQUIRE(parse_texture_file(probe->file(), file) == TextureFileCheck::Ok);
    EMBER_CHECK(file.header->format == TexelFormat::Indexed8);
    EMBER_CHECK_EQ(file.header->width, 64u);
    EMBER_CHECK_EQ(file.levels.size(), 4u);
    for (u32 l = 0; l < file.levels.size(); ++l)
    {
        EMBER_CHECK_EQ(file.levels[l].width, 64u >> l);
        EMBER_CHECK_EQ(file.levels[l].height, 64u >> l);
        EMBER_CHECK_EQ(file.levels[l].buffer_width % 2, 0u);
    }
    EMBER_CHECK_EQ(file.levels[0].block, 0u);
    EMBER_CHECK_EQ(file.clut.size(), 256u);
    bool opaque = true;
    for (const u32 word : file.clut)
    {
        opaque = opaque && (word >> 24) == 0x80;
    }
    EMBER_CHECK(opaque);
    EMBER_CHECK_EQ(file.header->file.flags, kTextureHasFallback);
    EMBER_CHECK(file.header->fallback == kProbeFallback);
    EMBER_CHECK_EQ(rect_blocks(file), file.header->blocks);
    EMBER_CHECK_EQ(reinterpret_cast<usize>(file.upload.data()) % 16, 0u);
    EMBER_CHECK_EQ(file.upload.size(), static_cast<usize>(file.header->blocks) * 256u);

    // Its fallback: the levels from 32 x 32, the same palette.
    TextureFile small;
    EMBER_REQUIRE(parse_texture_file(fallback->file(), small) == TextureFileCheck::Ok);
    EMBER_CHECK_EQ(small.header->file.flags, kTextureIsFallback);
    EMBER_CHECK_EQ(small.header->width, 32u);
    EMBER_CHECK_EQ(small.levels.size(), 3u);
    EMBER_CHECK(small.header->fallback.value == 0);
    EMBER_CHECK(std::memcmp(small.clut.data(), file.clut.data(), file.clut.size_bytes()) == 0);

    // Indexed4: a whole CLUT, its first 16 colours used (the rest black), 32 x 32 down to 8 x 8,
    // no fallback at 32 x 32.
    EMBER_REQUIRE(parse_texture_file(nibbles->file(), file) == TextureFileCheck::Ok);
    EMBER_CHECK(file.header->format == TexelFormat::Indexed4);
    EMBER_CHECK_EQ(file.clut.size(), 256u);
    EMBER_CHECK_EQ(file.clut[decode::gs_csm1_index(16)], 0x80000000u);
    EMBER_CHECK_EQ(file.levels.size(), 3u);
    EMBER_CHECK_EQ(file.header->file.flags, 0u);

    // Rgba5551 16 x 16 and 8 x 8; Rgba32 32 x 16 without mips. No palettes.
    EMBER_REQUIRE(parse_texture_file(cells->file(), file) == TextureFileCheck::Ok);
    EMBER_CHECK(file.header->format == TexelFormat::Rgba5551);
    EMBER_CHECK_EQ(file.levels.size(), 2u);
    EMBER_CHECK(file.clut.empty());
    EMBER_REQUIRE(parse_texture_file(glass->file(), file) == TextureFileCheck::Ok);
    EMBER_CHECK(file.header->format == TexelFormat::Rgba32);
    EMBER_CHECK_EQ(file.levels.size(), 1u);
    EMBER_CHECK_EQ(file.header->height, 16u);

    fixture.manager.release(assets);
}

EMBER_TEST(Etex, RefusesDamagedFiles)
{
    Fixture fixture;
    EMBER_REQUIRE(fixture.init());

    Asset<Captured> asset;
    const Captured* probe = load_file(fixture, kProbe, asset);
    EMBER_REQUIRE(probe != nullptr);

    // A copy for each damage, checked against the result it must give.
    Captured copy;
    copy.bytes = mem::make_unique<u8[]>(mem::Tag::Assets, probe->size, mem::Alignment::Align16);
    copy.size = probe->size;
    const auto damaged = [&](auto damage)
    {
        std::memcpy(copy.bytes.get(), probe->bytes.get(), probe->size);
        damage(copy.mutable_file());
        TextureFile file;
        return parse_texture_file(copy.file(), file);
    };

    TextureFile file;
    EMBER_CHECK(parse_texture_file(probe->file().first(100), file) == TextureFileCheck::TooSmall);
    EMBER_CHECK(parse_texture_file(probe->file().subspan(4), file) == TextureFileCheck::TooSmall);
    EMBER_CHECK(file.header == nullptr);

    EMBER_CHECK(damaged([](std::span<u8> f) { f[28] = 9; }) == TextureFileCheck::BadFormat);
    EMBER_CHECK(damaged([](std::span<u8> f) { header_of(f).width = 48; }) == TextureFileCheck::BadSize);
    EMBER_CHECK(damaged([](std::span<u8> f) { header_of(f).height = 2048; }) == TextureFileCheck::BadSize);
    EMBER_CHECK(damaged([](std::span<u8> f) { header_of(f).levels = 0; }) == TextureFileCheck::BadLevels);
    EMBER_CHECK(damaged([](std::span<u8> f) { header_of(f).levels = 8; }) == TextureFileCheck::BadLevels);
    EMBER_CHECK(damaged([](std::span<u8> f) { header_of(f).level[1].width = 16; }) == TextureFileCheck::BadLevels);
    EMBER_CHECK(damaged([](std::span<u8> f) { header_of(f).level[0].buffer_width = 1; }) ==
                TextureFileCheck::BadLevels);
    EMBER_CHECK(damaged([](std::span<u8> f) { header_of(f).palette_colors = 16; }) == TextureFileCheck::BadPalette);
    EMBER_CHECK(damaged([](std::span<u8> f) { header_of(f).upload_offset += 4; }) == TextureFileCheck::BadSection);
    EMBER_CHECK(damaged([](std::span<u8> f) { header_of(f).palette_offset += 2; }) == TextureFileCheck::BadSection);
    EMBER_CHECK(damaged([](std::span<u8> f) { header_of(f).rect_count = 0x10000000u; }) ==
                TextureFileCheck::BadSection);
    EMBER_CHECK(damaged([](std::span<u8> f) { header_of(f).palette_offset = 0xFFFFFF00u; }) ==
                TextureFileCheck::BadSection);
    EMBER_CHECK(damaged([](std::span<u8> f) { rect_of(f, 0).x = 4; }) == TextureFileCheck::BadRect);
    EMBER_CHECK(damaged([](std::span<u8> f) { rect_of(f, 0).width = 72; }) == TextureFileCheck::BadRect);
    EMBER_CHECK(damaged([](std::span<u8> f) { rect_of(f, 0).qword_offset = header_of(f).upload_qwords; }) ==
                TextureFileCheck::BadRect);
    EMBER_CHECK(damaged([](std::span<u8> f) { header_of(f).blocks += 1; }) == TextureFileCheck::BadCoverage);
    EMBER_CHECK(damaged([](std::span<u8> f) { header_of(f).level[3].block = header_of(f).blocks; }) ==
                TextureFileCheck::LevelOutside);

    // Undamaged, the copy reads.
    EMBER_CHECK(damaged([](std::span<u8>) {}) == TextureFileCheck::Ok);
    EMBER_CHECK(std::strcmp(texture_file_check_name(TextureFileCheck::BadCoverage), "BadCoverage") == 0);

    fixture.manager.release(asset);
}
