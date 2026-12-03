// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: hash_map.hpp
// Brief: HashMap<K, V, H>: open addressing with linear probing over a power-of-two slot count,
//        backward-shift erase (no tombstones), storage from one mem::alloc at init().
//
//   HashMap<StringId, Material*> materials;
//   if (!materials.init(512, mem::Tag::Assets)) { ... }   // or the (max_elements, tag) constructor
//   materials.insert(id, material);        // overwrites an existing key; Debug asserts when full (D-38)
//   if (Material** m = materials.find(id)) { ... }
//   materials.erase(id);
//   for (auto [key, value] : materials) { ... }   // slot order
//
// init(max_elements) sizes the table so max_elements fill at most 3/4 of the slots, so the load
// factor bound holds by construction and inserting past max_elements is the "full" case. The slots
// keep each entry's 32-bit hash (0 marks an empty slot; a key that hashes to 0 is stored as 1):
// probes compare hashes before keys, and erase finds each entry's home slot without rehashing.
// Inserting or erasing invalidates pointers into the map and any iteration in progress.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/bits.hpp"
#include "ember/engine/containers/detail.hpp"
#include "ember/engine/hash.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/types.hpp"

#include <cstring>
#include <new>
#include <type_traits>
#include <utility>

namespace ember
{

template<typename K, typename V, typename H = Hash<K>>
class HashMap final
{
    static constexpr mem::Alignment kAlignment =
        mem::alignment_bytes(mem::alignment_for<K>()) >= mem::alignment_bytes(mem::alignment_for<V>())
            ? mem::alignment_for<K>()
            : mem::alignment_for<V>();

    template<bool Const>
    struct Entry
    {
        const K& key;
        std::conditional_t<Const, const V&, V&> value;
    };

    template<bool Const>
    class Iterator final
    {
    public:
        using Map = std::conditional_t<Const, const HashMap, HashMap>;

        Iterator(Map* map, u32 index)
            : m_map{ map }
            , m_index{ index }
        {
            skip_empty();
        }

        Entry<Const> operator*() const { return { m_map->m_keys[m_index], m_map->m_values[m_index] }; }

        Iterator& operator++()
        {
            ++m_index;
            skip_empty();
            return *this;
        }

        bool operator==(const Iterator& other) const { return m_index == other.m_index; }

    private:
        void skip_empty()
        {
            while (m_index < m_map->m_slot_count && m_map->m_hashes[m_index] == 0)
            {
                ++m_index;
            }
        }

        Map* m_map;
        u32 m_index;
    };

public:
    static constexpr u32 kMaxElements = 1u << 28;

    HashMap() = default;

    // init() that treats out of memory as fatal, like mem::alloc.
    HashMap(u32 max_elements, mem::Tag tag)
    {
        if (!init(max_elements, tag)) [[unlikely]]
        {
            fatal_error("HashMap: out of memory for %u elements (tag %s)", max_elements, mem::tag_name(tag));
        }
    }

    ~HashMap() { shutdown(); }

    HashMap(const HashMap&) = delete;
    HashMap& operator=(const HashMap&) = delete;

    HashMap(HashMap&& other) { take(other); }

    HashMap& operator=(HashMap&& other)
    {
        if (this != &other)
        {
            shutdown();
            take(other);
        }

        return *this;
    }

    // Room for `max_elements` entries, charged to `tag`. False when out of memory; the map stays
    // uninitialized.
    bool init(u32 max_elements, mem::Tag tag)
    {
        EMBER_ASSERT_MSG(m_hashes == nullptr, "HashMap initialized twice");
        EMBER_ASSERT_MSG(max_elements != 0 && max_elements <= kMaxElements, "HashMap of %u elements", max_elements);

        // The smallest power of two with max_elements <= 3/4 of it: ceil(max * 4 / 3) slots.
        const u32 slot_count = next_power_of_two(max_elements + (max_elements + 2) / 3);

        // Layout: hashes, then keys, then values, each aligned for its type. 64-bit sizes: the
        // products can pass 4 GiB on PS2's 32-bit usize before the check below.
        const u64 keys_offset = align_up(u64{ sizeof(u32) } * slot_count, alignof(K));
        const u64 values_offset = align_up(keys_offset + u64{ sizeof(K) } * slot_count, alignof(V));
        const u64 bytes = values_offset + u64{ sizeof(V) } * slot_count;

        if (bytes > static_cast<usize>(-1))
        {
            return false;
        }

        u8* const memory = static_cast<u8*>(mem::try_alloc(static_cast<usize>(bytes), tag, kAlignment));

        if (memory == nullptr)
        {
            return false;
        }

        m_hashes = static_cast<u32*>(static_cast<void*>(memory));
        m_keys = static_cast<K*>(static_cast<void*>(memory + static_cast<usize>(keys_offset)));
        m_values = static_cast<V*>(static_cast<void*>(memory + static_cast<usize>(values_offset)));
        m_slot_count = slot_count;
        m_mask = slot_count - 1;
        m_max = max_elements;
        m_size = 0;

        std::memset(m_hashes, 0, sizeof(u32) * slot_count);
        return true;
    }

    // Destroys every entry and frees the storage. Safe to call twice.
    void shutdown()
    {
        if (m_hashes != nullptr)
        {
            clear();
            mem::free(m_hashes);
            reset();
        }
    }

    bool is_initialized() const { return m_hashes != nullptr; }
    u32 size() const { return m_size; }
    u32 max_size() const { return m_max; }
    u32 slot_count() const { return m_slot_count; }
    bool empty() const { return m_size == 0; }
    bool full() const { return m_size == m_max; }

    // nullptr when absent.
    V* find(const K& key)
    {
        if (m_size == 0)
        {
            return nullptr;
        }

        const u32 index = probe(key, hash_of(key));
        return m_hashes[index] != 0 ? &m_values[index] : nullptr;
    }

    const V* find(const K& key) const { return const_cast<HashMap*>(this)->find(key); }

    bool contains(const K& key) const { return find(key) != nullptr; }

    // Adds `key` or overwrites its value, and returns the stored value. A new key past
    // max_size() Debug asserts; unchecked in Profile/Release (D-38).
    V* insert(const K& key, V value)
    {
        // Debug takes the checked path so the assert can see a full map.
        V* const stored = insert_or_assign(key, std::move(value), EMBER_ENABLE_ASSERTS != 0);
        EMBER_ASSERT_MSG(stored != nullptr, "HashMap full (%u elements)", m_max);
        return stored;
    }

    // As insert(), but a new key past max_size() returns nullptr and changes nothing.
    V* try_insert(const K& key, V value) { return insert_or_assign(key, std::move(value), true); }

    // False when the key was absent.
    bool erase(const K& key)
    {
        if (m_size == 0)
        {
            return false;
        }

        u32 hole = probe(key, hash_of(key));

        if (m_hashes[hole] == 0)
        {
            return false;
        }

        detail::destroy_elements(&m_keys[hole], 1);
        detail::destroy_elements(&m_values[hole], 1);

        // Backward shift: pull later entries of the run into the hole unless their home slot lies
        // cyclically after the hole (moving them would put them before their home).
        u32 index = hole;

        for (;;)
        {
            index = (index + 1) & m_mask;
            const u32 hash = m_hashes[index];

            if (hash == 0)
            {
                break;
            }

            const u32 home = hash & m_mask;

            if (((index - home) & m_mask) >= ((index - hole) & m_mask))
            {
                m_hashes[hole] = hash;
                detail::relocate_element(&m_keys[hole], &m_keys[index]);
                detail::relocate_element(&m_values[hole], &m_values[index]);
                hole = index;
            }
        }

        m_hashes[hole] = 0;
        --m_size;
        return true;
    }

    // Destroys every entry; the storage stays.
    void clear()
    {
        if constexpr (!std::is_trivially_destructible_v<K> || !std::is_trivially_destructible_v<V>)
        {
            for (u32 i = 0; i < m_slot_count; ++i)
            {
                if (m_hashes[i] != 0)
                {
                    detail::destroy_elements(&m_keys[i], 1);
                    detail::destroy_elements(&m_values[i], 1);
                }
            }
        }

        if (m_hashes != nullptr)
        {
            std::memset(m_hashes, 0, sizeof(u32) * m_slot_count);
        }

        m_size = 0;
    }

    Iterator<false> begin() { return { this, 0 }; }
    Iterator<false> end() { return { this, m_slot_count }; }
    Iterator<true> begin() const { return { this, 0 }; }
    Iterator<true> end() const { return { this, m_slot_count }; }

private:
    static constexpr u64 align_up(u64 value, usize alignment)
    {
        return (value + alignment - 1) & ~u64{ alignment - 1 };
    }

    static u32 hash_of(const K& key)
    {
        const u32 hash = H{}(key);
        return hash != 0 ? hash : 1;
    }

    // The slot holding `key`, or the empty slot that ends its run. Terminates because at least a
    // quarter of the slots are always empty.
    u32 probe(const K& key, u32 hash) const
    {
        u32 index = hash & m_mask;

        for (;;)
        {
            const u32 stored = m_hashes[index];

            if (stored == 0 || (stored == hash && m_keys[index] == key))
            {
                return index;
            }

            index = (index + 1) & m_mask;
        }
    }

    // nullptr only when `checked`, the key is new and the map is full.
    V* insert_or_assign(const K& key, V&& value, bool checked)
    {
        EMBER_ASSERT_MSG(m_hashes != nullptr, "HashMap used before init()");

        const u32 hash = hash_of(key);
        const u32 index = probe(key, hash);

        if (m_hashes[index] != 0)
        {
            m_values[index] = std::move(value);
            return &m_values[index];
        }

        if (m_size == m_max && checked)
        {
            return nullptr;
        }

        ::new (static_cast<void*>(&m_keys[index])) K(key);
        ::new (static_cast<void*>(&m_values[index])) V(std::move(value));
        m_hashes[index] = hash;
        ++m_size;
        return &m_values[index];
    }

    void reset()
    {
        m_hashes = nullptr;
        m_keys = nullptr;
        m_values = nullptr;
        m_slot_count = 0;
        m_mask = 0;
        m_max = 0;
        m_size = 0;
    }

    void take(HashMap& other)
    {
        m_hashes = other.m_hashes;
        m_keys = other.m_keys;
        m_values = other.m_values;
        m_slot_count = other.m_slot_count;
        m_mask = other.m_mask;
        m_max = other.m_max;
        m_size = other.m_size;
        other.reset();
    }

    u32* m_hashes = nullptr; // The allocation starts here.
    K* m_keys = nullptr;
    V* m_values = nullptr;
    u32 m_slot_count = 0;
    u32 m_mask = 0;
    u32 m_max = 0;
    u32 m_size = 0;
};

} // namespace ember
