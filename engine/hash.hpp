// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: hash.hpp
// Brief: Non-cryptographic hashes: FNV-1a over bytes and strings, murmur3's fmix finalizers for
//        integer keys. All constexpr, so string hashes can be computed at compile time.
//
// Hash<K> is the hasher HashMap uses by default: integer, enum and pointer keys go through fmix;
// other key types specialize it next to their definition (StringId in string_id.hpp, Handle<T>
// in containers/pool.hpp).
//
// FNV-1a 32 is also the checksum the cooked asset formats carry; the Rust tools must agree with
// it bit for bit. The EE has no 64-bit multiply instruction (no dmult), so fnv1a64() and
// hash_u64() go through a libgcc call there: prefer the 32-bit versions in per-frame EE code.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

#include <string_view>
#include <type_traits>

namespace ember
{

constexpr u32 kFnv1a32Basis = 2166136261u;
constexpr u32 kFnv1a32Prime = 16777619u;
constexpr u64 kFnv1a64Basis = 14695981039346656037ull;
constexpr u64 kFnv1a64Prime = 1099511628211ull;

// Mixes one byte, for hashes gathered from several places (names, separators).
constexpr u32 fnv1a32_byte(u32 hash, u8 byte)
{
    return (hash ^ byte) * kFnv1a32Prime;
}

constexpr u64 fnv1a64_byte(u64 hash, u8 byte)
{
    return (hash ^ byte) * kFnv1a64Prime;
}

// Continue `hash` over `text`: pass a previous result to hash discontiguous pieces.
constexpr u32 fnv1a32(std::string_view text, u32 hash = kFnv1a32Basis)
{
    for (const char c : text)
    {
        hash = fnv1a32_byte(hash, static_cast<u8>(c));
    }

    return hash;
}

constexpr u64 fnv1a64(std::string_view text, u64 hash = kFnv1a64Basis)
{
    for (const char c : text)
    {
        hash = fnv1a64_byte(hash, static_cast<u8>(c));
    }

    return hash;
}

// The same over raw bytes (not constexpr: it reads through a void pointer).
inline u32 fnv1a32_bytes(const void* bytes, usize length, u32 hash = kFnv1a32Basis)
{
    const u8* const data = static_cast<const u8*>(bytes);

    for (usize i = 0; i < length; ++i)
    {
        hash = fnv1a32_byte(hash, data[i]);
    }

    return hash;
}

inline u64 fnv1a64_bytes(const void* bytes, usize length, u64 hash = kFnv1a64Basis)
{
    const u8* const data = static_cast<const u8*>(bytes);

    for (usize i = 0; i < length; ++i)
    {
        hash = fnv1a64_byte(hash, data[i]);
    }

    return hash;
}

// murmur3's fmix32: every input bit affects every output bit. A bijection, so distinct keys never
// collide; zero maps to zero. For hash-table keys that are integers, indices or handles.
constexpr u32 hash_u32(u32 value)
{
    value ^= value >> 16;
    value *= 0x85EBCA6Bu;
    value ^= value >> 13;
    value *= 0xC2B2AE35u;
    value ^= value >> 16;
    return value;
}

// murmur3's fmix64; the same properties for 64-bit keys.
constexpr u64 hash_u64(u64 value)
{
    value ^= value >> 33;
    value *= 0xFF51AFD7ED558CCDull;
    value ^= value >> 33;
    value *= 0xC4CEB9FE1A85EC53ull;
    value ^= value >> 33;
    return value;
}

// The default hasher for hash-table keys: a 32-bit hash of `key`. Keys of 64 bits fold through
// hash_u64 (a libgcc multiply on the EE). Specialize it for other key types.
template<typename K>
struct Hash
{
    u32 operator()(const K& key) const
    {
        if constexpr (std::is_integral_v<K> || std::is_enum_v<K>)
        {
            if constexpr (sizeof(K) <= sizeof(u32))
            {
                return hash_u32(static_cast<u32>(key));
            }
            else
            {
                const u64 hash = hash_u64(static_cast<u64>(key));
                return static_cast<u32>(hash ^ (hash >> 32));
            }
        }
        else if constexpr (std::is_pointer_v<K>)
        {
            return Hash<usize>{}(reinterpret_cast<usize>(key));
        }
        else
        {
            static_assert(sizeof(K) == 0, "no Hash<K> for this key type: specialize ember::Hash");
            return 0;
        }
    }
};

// Text keys hash their bytes (FNV-1a). A HashMap keyed by std::string_view stores the views, not
// the text: the text must stay put while the map holds them.
template<>
struct Hash<std::string_view>
{
    u32 operator()(std::string_view key) const { return fnv1a32(key); }
};

} // namespace ember
