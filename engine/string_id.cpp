// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: string_id.cpp
// Brief: The Debug name table behind register_string_id() and string_id_name(): open addressing
//        with linear probing over kMaxStringIdNames slots, names packed into one char array.
//        Nothing is ever removed, so there are no tombstones.
// ================================================================================================

#include "ember/engine/string_id.hpp"
#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"

#include <cstring>

namespace ember
{
namespace
{

static_assert((kMaxStringIdNames & (kMaxStringIdNames - 1)) == 0, "slot count must be a power of two");

#if EMBER_BUILD_DEBUG

struct NameSlot
{
    u32 hash;
    u32 offset_plus_one; // 0: empty slot. Otherwise 1 + the name's offset in s_storage.
};

// A slot is left free so a probe for an unknown id always reaches an empty slot.
constexpr u32 kMaxRecordedNames = kMaxStringIdNames - 1;

static NameSlot s_slots[kMaxStringIdNames] = {};
static char s_storage[kStringIdNameStorage] = {};
static u32 s_storage_used = 0;
static u32 s_name_count = 0;
static bool s_full_warned = false;

const char* name_at(const NameSlot& slot)
{
    return &s_storage[slot.offset_plus_one - 1];
}

bool name_equals(const NameSlot& slot, std::string_view text)
{
    const char* const name = name_at(slot);
    return std::strlen(name) == text.size() && std::memcmp(name, text.data(), text.size()) == 0;
}

// The slot holding `hash`, or the empty slot where it would go.
NameSlot& find_slot(u32 hash)
{
    u32 index = hash & (kMaxStringIdNames - 1);

    while (s_slots[index].offset_plus_one != 0 && s_slots[index].hash != hash)
    {
        index = (index + 1) & (kMaxStringIdNames - 1);
    }

    return s_slots[index];
}

#endif // EMBER_BUILD_DEBUG

} // namespace

namespace detail
{

StringIdRecord record_string_id_name([[maybe_unused]] StringId id, [[maybe_unused]] std::string_view text)
{
#if EMBER_BUILD_DEBUG
    NameSlot& slot = find_slot(id.value);

    if (slot.offset_plus_one != 0)
    {
        return name_equals(slot, text) ? StringIdRecord::Known : StringIdRecord::Collision;
    }

    const usize bytes = text.size() + 1;
    if (s_name_count >= kMaxRecordedNames || bytes > kStringIdNameStorage - s_storage_used) [[unlikely]]
    {
        return StringIdRecord::Full;
    }

    std::memcpy(&s_storage[s_storage_used], text.data(), text.size());
    s_storage[s_storage_used + text.size()] = '\0';

    slot.hash = id.value;
    slot.offset_plus_one = s_storage_used + 1;

    s_storage_used += static_cast<u32>(bytes);
    ++s_name_count;

    return StringIdRecord::Added;
#else  // EMBER_BUILD_DEBUG
    return StringIdRecord::Full;
#endif // EMBER_BUILD_DEBUG
}

void reset_string_id_names()
{
#if EMBER_BUILD_DEBUG
    std::memset(s_slots, 0, sizeof(s_slots));
    s_storage_used = 0;
    s_name_count = 0;
    s_full_warned = false;
#endif // EMBER_BUILD_DEBUG
}

} // namespace detail

StringId register_string_id(std::string_view text)
{
    const StringId id{ text };

#if EMBER_BUILD_DEBUG
    switch (detail::record_string_id_name(id, text))
    {
    case detail::StringIdRecord::Added:
    case detail::StringIdRecord::Known: break;

    case detail::StringIdRecord::Collision:
        fatal_error("StringId collision: \"%.*s\" and \"%s\" both hash to 0x%08X", static_cast<int>(text.size()),
                    text.data(), string_id_name(id), id.value);

    case detail::StringIdRecord::Full:
        if (!s_full_warned)
        {
            log::warning(log::Channel::Core,
                         "StringId name table full (%u names, %u bytes); later names are not recorded", s_name_count,
                         s_storage_used);
            s_full_warned = true;
        }
        break;
    }
#endif // EMBER_BUILD_DEBUG

    return id;
}

const char* string_id_name([[maybe_unused]] StringId id)
{
#if EMBER_BUILD_DEBUG
    const NameSlot& slot = find_slot(id.value);
    return slot.offset_plus_one != 0 ? name_at(slot) : nullptr;
#else  // EMBER_BUILD_DEBUG
    return nullptr;
#endif // EMBER_BUILD_DEBUG
}

} // namespace ember
