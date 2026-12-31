// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: surface_files_tests.cpp
// Brief: `.emat` and `.edis` files as ember-cook cooks them (engine/tests/data/assets/
//        surfaces.package.json: bump-cube's bricks and displace-cube's bricks height map, at 128),
//        read through assets/surface_files.hpp: the maps, normals and points; then each check
//        reached by one damaged field of a copy.
// ================================================================================================

#include "ember/engine/assets/asset_id.hpp"
#include "ember/engine/assets/surface_files.hpp"
#include "ember/engine/math/vector.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/test/test.hpp"
#include "ember/engine/tests/unit/assets/captured_files.hpp"

#include <cstring>

using namespace ember;
using namespace ember::assets;

namespace
{

constexpr const char* kSurfacePackage = "data/packages/ember-unit-tests/surfaces.epk";
constexpr AssetId kBricks = asset_id("bricks.emat");
constexpr AssetId kBricksDisplacement = asset_id("bricks.edis");

using Material = test_fixtures::Captured<AssetType::Material>;
using Displacement = test_fixtures::Captured<AssetType::Displacement>;

template<typename T>
T& header_in(std::span<u8> file)
{
    return *static_cast<T*>(static_cast<void*>(file.data()));
}

// The distinct indices a map uses.
u32 distinct_indices(const TextureFile& map)
{
    const usize texels = static_cast<usize>(map.levels[0].width) * map.levels[0].height;
    const mem::UniquePtr<u8[]> indices = mem::make_unique<u8[]>(mem::Tag::Tests, texels);
    if (!decode_texture_level(map, 0, { indices.get(), texels }, mem::Tag::Tests))
    {
        return 0;
    }

    bool used[256] = {};
    for (usize i = 0; i < texels; ++i)
    {
        used[indices[i]] = true;
    }
    u32 count = 0;
    for (const bool u : used)
    {
        count += u ? 1u : 0u;
    }
    return count;
}

} // namespace

EMBER_TEST(SurfaceFiles, ReadsTheCookedMaterial)
{
    test_fixtures::CapturedPackage fixture;
    EMBER_REQUIRE(fixture.init(kSurfacePackage));
    Asset<Material> asset;
    const Material* bricks = fixture.load(kBricks, asset);
    EMBER_REQUIRE(bricks != nullptr);

    MaterialFile file;
    EMBER_REQUIRE(parse_material_file(bricks->file(), true, file) == SurfaceFileCheck::Ok);
    EMBER_CHECK_EQ(file.header->width, 128u);
    EMBER_CHECK_EQ(file.header->height, 128u);
    EMBER_CHECK_EQ(file.normals.size(), 256u);

    // Both maps Indexed8 of one level; the colour map's CLUT opaque, the normal map without one.
    EMBER_CHECK(file.color.header->format == TexelFormat::Indexed8 && file.color.levels.size() == 1);
    EMBER_CHECK(file.normal.header->format == TexelFormat::Indexed8 && file.normal.levels.size() == 1);
    u32 not_opaque = 0;
    for (const u32 word : file.color.clut)
    {
        not_opaque += (word >> 24) == 0x80 ? 0u : 1u;
    }
    EMBER_CHECK_EQ(not_opaque, 0u);
    EMBER_CHECK(file.normal.clut.empty());
    EMBER_CHECK_EQ(file.normal.header->file.flags, kTextureNoPalette);

    // Unit normals, and a bricks normal map faces mostly out of the surface (+z).
    u32 not_unit = 0;
    f32 z_sum = 0.0f;
    for (const Vec3& n : file.normals)
    {
        const f32 length_sq = length_squared(n);
        not_unit += length_sq > 0.9999f && length_sq < 1.0001f ? 0u : 1u;
        z_sum += n.z;
    }
    EMBER_CHECK_EQ(not_unit, 0u);
    EMBER_CHECK(z_sum / static_cast<f32>(file.normals.size()) > 0.5f);

    // The maps use their palettes: many distinct indices, not a handful.
    EMBER_CHECK(distinct_indices(file.color) > 128u);
    EMBER_CHECK(distinct_indices(file.normal) > 128u);

    fixture.manager.release(asset);
}

EMBER_TEST(SurfaceFiles, ReadsTheCookedDisplacement)
{
    test_fixtures::CapturedPackage fixture;
    EMBER_REQUIRE(fixture.init(kSurfacePackage));
    Asset<Displacement> asset;
    const Displacement* bricks = fixture.load(kBricksDisplacement, asset);
    EMBER_REQUIRE(bricks != nullptr);

    DisplacementFile file;
    EMBER_REQUIRE(parse_displacement_file(bricks->file(), true, file) == SurfaceFileCheck::Ok);
    EMBER_CHECK_EQ(file.header->size, 128u);
    EMBER_CHECK(file.header->depth > 0.059f && file.header->depth < 0.061f);
    EMBER_CHECK(file.header->gradient_scale > 0.0f);
    EMBER_CHECK(file.relief_normals.size() > 0 && file.relief_normals.size() <= 256);
    EMBER_CHECK(file.relief.clut.empty());

    // Each level's points in place for DMA; a surface's border points are exactly 0 at every level
    // (the first point of the first patch is the surface's corner).
    for (u32 l = 0; l < kDisplacementFileLevels; ++l)
    {
        EMBER_CHECK_EQ(file.levels[l].size(), displacement_file_level_points(1u << l));
        EMBER_CHECK_EQ(reinterpret_cast<usize>(file.levels[l].data()) % 16, 0u);
        EMBER_CHECK_EQ(file.levels[l][0].lanes[0], 0);
    }

    // The heights are 0 to 1 (0 to 32767), and the bricks are not flat.
    s16 highest = 0;
    for (const DisplacementFilePoint& point : file.levels[3])
    {
        highest = point.lanes[0] > highest ? point.lanes[0] : highest;
    }
    EMBER_CHECK(highest > 8192);
    EMBER_CHECK(distinct_indices(file.relief) > 64u);

    fixture.manager.release(asset);
}

EMBER_TEST(SurfaceFiles, RefusesDamagedFiles)
{
    test_fixtures::CapturedPackage fixture;
    EMBER_REQUIRE(fixture.init(kSurfacePackage));
    Asset<Material> material_asset;
    Asset<Displacement> displacement_asset;
    const Material* bricks = fixture.load(kBricks, material_asset);
    const Displacement* relief = fixture.load(kBricksDisplacement, displacement_asset);
    EMBER_REQUIRE(bricks != nullptr && relief != nullptr);

    Material material = bricks->copy();
    const auto material_damaged = [&](auto damage)
    {
        std::memcpy(material.bytes.get(), bricks->bytes.get(), bricks->size);
        damage(material.mutable_file());
        MaterialFile file;
        return parse_material_file(material.file(), true, file);
    };
    using M = MaterialHeader;

    MaterialFile file;
    EMBER_CHECK(parse_material_file(bricks->file().first(20), true, file) == SurfaceFileCheck::TooSmall);
    EMBER_CHECK(material_damaged([](std::span<u8> f) { header_in<M>(f).width = 96; }) == SurfaceFileCheck::BadSize);
    EMBER_CHECK(material_damaged([](std::span<u8> f) { header_in<M>(f).normal_count = 300; }) ==
                SurfaceFileCheck::BadNormals);
    EMBER_CHECK(material_damaged([](std::span<u8> f) { header_in<M>(f).normals_offset += 2; }) ==
                SurfaceFileCheck::BadNormals);
    EMBER_CHECK(material_damaged([](std::span<u8> f) { header_in<M>(f).color_offset += 8; }) ==
                SurfaceFileCheck::BadMap);
    EMBER_CHECK(material_damaged([](std::span<u8> f) { header_in<M>(f).normal_bytes = 0xFFFFFFF0u; }) ==
                SurfaceFileCheck::BadMap);
    // A byte of the colour map's pixels: its own FileHeader's hash catches it.
    EMBER_CHECK(material_damaged([](std::span<u8> f) { f[header_in<M>(f).color_offset + 400] ^= 1; }) ==
                SurfaceFileCheck::BadMapHeader);
    // The maps' sizes against the material's.
    EMBER_CHECK(material_damaged(
                    [](std::span<u8> f)
                    {
                        header_in<M>(f).width = 64;
                        header_in<M>(f).height = 64;
                    }) == SurfaceFileCheck::BadMapShape);
    // The two maps swapped: a CLUT where none goes.
    EMBER_CHECK(material_damaged(
                    [](std::span<u8> f)
                    {
                        M& h = header_in<M>(f);
                        const u32 offset = h.color_offset;
                        const u32 bytes = h.color_bytes;
                        h.color_offset = h.normal_offset;
                        h.color_bytes = h.normal_bytes;
                        h.normal_offset = offset;
                        h.normal_bytes = bytes;
                    }) == SurfaceFileCheck::BadMapPalette);

    Displacement displacement = relief->copy();
    const auto displacement_damaged = [&](auto damage)
    {
        std::memcpy(displacement.bytes.get(), relief->bytes.get(), relief->size);
        damage(displacement.mutable_file());
        DisplacementFile out;
        return parse_displacement_file(displacement.file(), true, out);
    };
    using D = DisplacementHeader;

    EMBER_CHECK(displacement_damaged([](std::span<u8> f) { header_in<D>(f).size = 2048; }) ==
                SurfaceFileCheck::BadSize);
    EMBER_CHECK(displacement_damaged([](std::span<u8> f) { header_in<D>(f).level_points[2] -= 2; }) ==
                SurfaceFileCheck::BadLevels);
    EMBER_CHECK(displacement_damaged([](std::span<u8> f) { header_in<D>(f).level_offset[1] += 8; }) ==
                SurfaceFileCheck::BadLevels);
    EMBER_CHECK(displacement_damaged([](std::span<u8> f) { header_in<D>(f).relief_normal_count = 257; }) ==
                SurfaceFileCheck::BadNormals);
    EMBER_CHECK(displacement_damaged([](std::span<u8> f) { header_in<D>(f).size = 64; }) ==
                SurfaceFileCheck::BadMapShape);

    // Undamaged, both copies read.
    EMBER_CHECK(material_damaged([](std::span<u8>) {}) == SurfaceFileCheck::Ok);
    EMBER_CHECK(displacement_damaged([](std::span<u8>) {}) == SurfaceFileCheck::Ok);
    EMBER_CHECK(std::strcmp(surface_file_check_name(SurfaceFileCheck::BadMapPalette), "BadMapPalette") == 0);

    fixture.manager.release(material_asset);
    fixture.manager.release(displacement_asset);
}
