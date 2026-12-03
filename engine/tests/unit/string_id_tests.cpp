// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: string_id_tests.cpp
// Brief: StringId hashing, the _sid literal, and the Debug name table (lookup, duplicate names,
//        collisions, capacity). Outside Debug the table is compiled out and records nothing.
// ================================================================================================

#include "ember/engine/string_id.hpp"
#include "ember/engine/test/test.hpp"

#include <cstdio>
#include <cstring>

using namespace ember;
using namespace ember::literals;

static_assert("Transform"_sid == StringId{ fnv1a32("Transform") });
static_assert("Transform"_sid != "Transforms"_sid);
static_assert(!StringId{}.is_valid());

namespace
{

// Empties the name table on entry and on exit, so tests don't see each other's names.
class NameTableScope final
{
public:
    NameTableScope() { detail::reset_string_id_names(); }
    ~NameTableScope() { detail::reset_string_id_names(); }
};

} // namespace

EMBER_TEST(StringId, LiteralMatchesRuntimeHash)
{
    const char* const name = "Transform";
    EMBER_CHECK(StringId{ std::string_view{ name } } == "Transform"_sid);
    EMBER_CHECK_EQ("Transform"_sid.value, 0xAD82ABBBu);
    EMBER_CHECK("Transform"_sid.is_valid());
}

EMBER_TEST(StringId, RegisterReturnsTheHash)
{
    NameTableScope scope;
    EMBER_CHECK(register_string_id("Transform") == "Transform"_sid);
    EMBER_CHECK(register_string_id("Transform") == "Transform"_sid); // Registering twice is fine.
}

EMBER_TEST(StringId, NameLookup)
{
    NameTableScope scope;
    register_string_id("Transform");
    register_string_id("Camera");

    if constexpr (kStringIdNames)
    {
        EMBER_REQUIRE(string_id_name("Transform"_sid) != nullptr);
        EMBER_CHECK(std::strcmp(string_id_name("Transform"_sid), "Transform") == 0);
        EMBER_CHECK(std::strcmp(string_id_name("Camera"_sid), "Camera") == 0);
    }
    else
    {
        EMBER_CHECK(string_id_name("Transform"_sid) == nullptr);
    }

    EMBER_CHECK(string_id_name("NeverRegistered"_sid) == nullptr);
}

EMBER_TEST(StringId, RecordReportsKnownAndCollision)
{
    NameTableScope scope;

    // "costarring" and "liquid" are a known FNV-1a 32 collision.
    EMBER_REQUIRE("costarring"_sid == "liquid"_sid);

    const detail::StringIdRecord first = detail::record_string_id_name("costarring"_sid, "costarring");
    const detail::StringIdRecord again = detail::record_string_id_name("costarring"_sid, "costarring");
    const detail::StringIdRecord clash = detail::record_string_id_name("liquid"_sid, "liquid");

    if constexpr (kStringIdNames)
    {
        EMBER_CHECK(first == detail::StringIdRecord::Added);
        EMBER_CHECK(again == detail::StringIdRecord::Known);
        EMBER_CHECK(clash == detail::StringIdRecord::Collision);
        EMBER_CHECK(std::strcmp(string_id_name("liquid"_sid), "costarring") == 0); // The first name stays.
    }
    else
    {
        EMBER_CHECK(first == detail::StringIdRecord::Full);
        EMBER_CHECK(clash == detail::StringIdRecord::Full);
    }
}

EMBER_TEST(StringId, TableFillsWithoutFailing)
{
    if constexpr (!kStringIdNames)
    {
        return;
    }

    NameTableScope scope;

    // More names than slots: the table fills, later records report Full, earlier names stay.
    u32 added = 0;
    u32 full = 0;

    for (u32 i = 0; i < kMaxStringIdNames + 16; ++i)
    {
        char name[16];
        const int length = std::snprintf(name, sizeof(name), "name%u", i);
        const std::string_view text{ name, static_cast<usize>(length) };

        switch (detail::record_string_id_name(StringId{ text }, text))
        {
        case detail::StringIdRecord::Added: ++added; break;
        case detail::StringIdRecord::Full: ++full; break;
        case detail::StringIdRecord::Known:
        case detail::StringIdRecord::Collision: break;
        }
    }

    EMBER_CHECK(added > 0 && added < kMaxStringIdNames);
    EMBER_CHECK(full >= 16);
    EMBER_CHECK(std::strcmp(string_id_name("name0"_sid), "name0") == 0);
}
