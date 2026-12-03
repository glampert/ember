// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: string_id.hpp
// Brief: StringId: a name reduced to its 32-bit FNV-1a hash, compared and stored as a u32.
//
//   using namespace ember::literals;
//   constexpr StringId kTransform = "Transform"_sid;           // hashed at compile time
//   const StringId id = register_string_id(name_from_asset);   // at load time
//
// Debug builds keep a name table so string_id_name() can print ids and so two different names
// that hash to the same id stop the program (fatal_error) instead of silently aliasing. Names
// enter the table through register_string_id(); a literal is hashed at compile time and is only
// known by name once someone registers the same text. Profile and Release keep no names:
// register_string_id() only hashes and string_id_name() returns nullptr.
//
// The table is fixed-size static storage (no heap before mem lands) and not thread-safe.
// ================================================================================================
#pragma once

#include "ember/engine/hash.hpp"
#include "ember/engine/types.hpp"

#include <string_view>

namespace ember
{

struct StringId final
{
    u32 value = 0; // 0 is "no id"; FNV-1a 32 of a real name is never expected to be 0.

    constexpr StringId() = default;

    constexpr explicit StringId(u32 hash)
        : value{ hash }
    {
    }

    constexpr explicit StringId(std::string_view text)
        : value{ fnv1a32(text) }
    {
    }

    constexpr bool is_valid() const { return value != 0; }

    friend constexpr bool operator==(StringId, StringId) = default;
};

static_assert(sizeof(StringId) == sizeof(u32));

// The id is already an FNV-1a hash; fmix spreads its low bits further for power-of-two tables.
template<>
struct Hash<StringId>
{
    u32 operator()(StringId id) const { return hash_u32(id.value); }
};

namespace literals
{

consteval StringId operator""_sid(const char* text, usize length)
{
    return StringId{ std::string_view{ text, length } };
}

} // namespace literals

#if EMBER_BUILD_DEBUG
constexpr bool kStringIdNames = true;
#else  // EMBER_BUILD_DEBUG
constexpr bool kStringIdNames = false;
#endif // EMBER_BUILD_DEBUG

constexpr u32 kMaxStringIdNames = 2048;         // Power of two: the table's slot count.
constexpr u32 kStringIdNameStorage = 32 * 1024; // Bytes for the names, NUL terminators included.

// Hashes `text` and, in Debug, records it. Two names with the same hash are a fatal_error. When
// the table is full a warning is logged once and later names are hashed but not recorded.
StringId register_string_id(std::string_view text);

// The registered name of `id`, or nullptr when unknown (always nullptr outside Debug).
const char* string_id_name(StringId id);

namespace detail
{

enum class StringIdRecord : u8
{
    Added,     // New name, now in the table.
    Known,     // The same name was already in the table.
    Collision, // A different name with the same hash is in the table; nothing recorded.
    Full,      // Table or name storage full (or names compiled out); nothing recorded.
};

// register_string_id() without the fatal_error, for tests.
StringIdRecord record_string_id_name(StringId id, std::string_view text);

// Empties the table. Tests only.
void reset_string_id_names();

} // namespace detail
} // namespace ember
