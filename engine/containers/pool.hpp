// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: pool.hpp
// Brief: Pool<T>: fixed-capacity object storage from one mem::alloc, addressed by Handle<T>
//        (index:20 | generation:12). A destroyed object's handle goes stale and get() returns
//        nullptr for it, even after the slot is reused.
//
//   Pool<Emitter> emitters;
//   if (!emitters.init(128, mem::Tag::Audio)) { ... }   // or the (capacity, tag) constructor
//   const Handle<Emitter> handle = emitters.create(args...);   // Debug asserts when full (D-38)
//   if (Emitter* emitter = emitters.get(handle)) { ... }      // nullptr once destroyed
//   emitters.destroy(handle);
//   for (Emitter& emitter : emitters) { ... }                 // live objects, slot order
//
// Each slot keeps a 12-bit generation (1 to 4095) and a live flag. Destroying an object bumps the
// generation, so its old handles stop matching. After 4095 reuses of one slot the generation
// wraps and a handle that old would match again: hold handles to short-lived objects briefly.
// A handle of 0 is never issued (generations start at 1), so a default Handle is invalid.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/hash.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/types.hpp"

#include <new>
#include <type_traits>
#include <utility>

namespace ember
{

template<typename T>
struct Handle final
{
    static constexpr u32 kIndexBits = 20;
    static constexpr u32 kGenerationBits = 12;
    static constexpr u32 kIndexMask = (1u << kIndexBits) - 1;
    static constexpr u32 kMaxGeneration = (1u << kGenerationBits) - 1;

    u32 value = 0; // 0 is invalid.

    constexpr Handle() = default;

    constexpr explicit Handle(u32 raw)
        : value{ raw }
    {
    }

    static constexpr Handle make(u32 index, u32 generation) { return Handle{ index | (generation << kIndexBits) }; }

    constexpr u32 index() const { return value & kIndexMask; }
    constexpr u32 generation() const { return value >> kIndexBits; }
    constexpr bool is_valid() const { return value != 0; }

    friend constexpr bool operator==(Handle, Handle) = default;
};

static_assert(sizeof(Handle<int>) == sizeof(u32));

// The invalid handle, by name: `return kInvalidHandle<Texture>;`.
template<typename T>
constexpr Handle<T> kInvalidHandle{};

template<typename T>
struct Hash<Handle<T>>
{
    u32 operator()(Handle<T> handle) const { return hash_u32(handle.value); }
};

template<typename T>
class Pool final
{
    // A free slot holds the next free index; a live one holds the object.
    union Slot
    {
        u32 next_free;
        alignas(T) u8 bytes[sizeof(T)];
    };

    static constexpr u32 kLive = 0x8000; // In a slot's generation word.
    static constexpr u32 kNoSlot = 0xFFFFFFFFu;

    template<bool Const>
    class Iterator final
    {
    public:
        using PoolType = std::conditional_t<Const, const Pool, Pool>;
        using Reference = std::conditional_t<Const, const T&, T&>;

        Iterator(PoolType* pool, u32 index)
            : m_pool{ pool }
            , m_index{ index }
        {
            skip_dead();
        }

        Reference operator*() const { return *m_pool->object_at(m_index); }

        Iterator& operator++()
        {
            ++m_index;
            skip_dead();
            return *this;
        }

        bool operator==(const Iterator& other) const { return m_index == other.m_index; }

    private:
        void skip_dead()
        {
            while (m_index < m_pool->m_capacity && (m_pool->m_generations[m_index] & kLive) == 0)
            {
                ++m_index;
            }
        }

        PoolType* m_pool;
        u32 m_index;
    };

public:
    static constexpr u32 kMaxCapacity = 1u << Handle<T>::kIndexBits;

    Pool() = default;

    // init() that treats out of memory as fatal, like mem::alloc.
    Pool(u32 capacity, mem::Tag tag)
    {
        if (!init(capacity, tag)) [[unlikely]]
        {
            fatal_error("Pool: out of memory for %u objects of %zu bytes (tag %s)", capacity, sizeof(T),
                        mem::tag_name(tag));
        }
    }

    ~Pool() { shutdown(); }

    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;

    Pool(Pool&& other) { take(other); }

    Pool& operator=(Pool&& other)
    {
        if (this != &other)
        {
            shutdown();
            take(other);
        }

        return *this;
    }

    // Room for `capacity` objects (at most kMaxCapacity), charged to `tag`. False when out of
    // memory; the pool stays uninitialized.
    bool init(u32 capacity, mem::Tag tag)
    {
        EMBER_ASSERT_MSG(m_slots == nullptr, "Pool initialized twice");
        EMBER_ASSERT_MSG(capacity != 0 && capacity <= kMaxCapacity, "Pool of %u objects", capacity);

        // Slots, then the generation words. 64-bit sizes: see HashMap::init.
        const u64 slot_bytes = u64{ sizeof(Slot) } * capacity;
        const u64 bytes = slot_bytes + u64{ sizeof(u16) } * capacity;

        if (bytes > static_cast<usize>(-1))
        {
            return false;
        }

        u8* const memory = static_cast<u8*>(mem::try_alloc(static_cast<usize>(bytes), tag, mem::alignment_for<Slot>()));

        if (memory == nullptr)
        {
            return false;
        }

        m_slots = static_cast<Slot*>(static_cast<void*>(memory));
        m_generations = static_cast<u16*>(static_cast<void*>(memory + static_cast<usize>(slot_bytes)));
        m_capacity = capacity;
        m_size = 0;

        // Free list in index order; every slot starts at generation 1, so no handle is ever 0.
        for (u32 i = 0; i < capacity; ++i)
        {
            m_slots[i].next_free = i + 1 < capacity ? i + 1 : kNoSlot;
            m_generations[i] = 1;
        }

        m_free = 0;
        return true;
    }

    // Destroys every live object and frees the storage. Safe to call twice.
    void shutdown()
    {
        if (m_slots != nullptr)
        {
            if constexpr (!std::is_trivially_destructible_v<T>)
            {
                for (u32 i = 0; i < m_capacity; ++i)
                {
                    if ((m_generations[i] & kLive) != 0)
                    {
                        object_at(i)->~T();
                    }
                }
            }

            mem::free(m_slots);
            reset();
        }
    }

    bool is_initialized() const { return m_slots != nullptr; }
    u32 capacity() const { return m_capacity; }
    u32 size() const { return m_size; }
    bool empty() const { return m_size == 0; }
    bool full() const { return m_size == m_capacity; }

    // Debug asserts when full; unchecked in Profile/Release (D-38).
    template<typename... Args>
    Handle<T> create(Args&&... args)
    {
        EMBER_ASSERT_MSG(m_slots != nullptr, "Pool used before init()");
        EMBER_ASSERT_MSG(!full(), "Pool full (capacity %u)", m_capacity);
        return emplace(std::forward<Args>(args)...);
    }

    // kInvalidHandle when full; nothing is constructed.
    template<typename... Args>
    Handle<T> try_create(Args&&... args)
    {
        if (m_free == kNoSlot)
        {
            return kInvalidHandle<T>;
        }

        return emplace(std::forward<Args>(args)...);
    }

    // Debug asserts on a stale or invalid handle; elsewhere such a handle is ignored.
    void destroy(Handle<T> handle)
    {
        T* const object = get(handle);
        EMBER_ASSERT_MSG(object != nullptr, "Pool: destroying a stale or invalid handle 0x%08X", handle.value);

        if (object == nullptr)
        {
            return;
        }

        object->~T();

        const u32 index = handle.index();
        const u32 generation = handle.generation();
        m_generations[index] = static_cast<u16>(generation == Handle<T>::kMaxGeneration ? 1 : generation + 1);
        m_slots[index].next_free = m_free;
        m_free = index;
        --m_size;
    }

    // nullptr for an invalid or stale handle.
    T* get(Handle<T> handle)
    {
        const u32 index = handle.index();

        if (index >= m_capacity || m_generations[index] != (handle.generation() | kLive))
        {
            return nullptr;
        }

        return object_at(index);
    }

    const T* get(Handle<T> handle) const { return const_cast<Pool*>(this)->get(handle); }

    bool contains(Handle<T> handle) const { return get(handle) != nullptr; }

    // The handle of a live object of this pool.
    Handle<T> handle_of(const T& object) const
    {
        const Slot* const slot = static_cast<const Slot*>(static_cast<const void*>(&object));
        EMBER_ASSERT_MSG(slot >= m_slots && slot < m_slots + m_capacity, "Pool: the object is not in this pool");

        const u32 index = static_cast<u32>(slot - m_slots);
        EMBER_ASSERT_MSG((m_generations[index] & kLive) != 0, "Pool: the object is not live");
        return Handle<T>::make(index, m_generations[index] & ~kLive);
    }

    Iterator<false> begin() { return { this, 0 }; }
    Iterator<false> end() { return { this, m_capacity }; }
    Iterator<true> begin() const { return { this, 0 }; }
    Iterator<true> end() const { return { this, m_capacity }; }

private:
    T* object_at(u32 index) const { return static_cast<T*>(static_cast<void*>(m_slots[index].bytes)); }

    template<typename... Args>
    Handle<T> emplace(Args&&... args)
    {
        const u32 index = m_free;
        m_free = m_slots[index].next_free; // Read before the object overwrites it.

        ::new (static_cast<void*>(m_slots[index].bytes)) T(std::forward<Args>(args)...);

        const u32 generation = m_generations[index];
        m_generations[index] = static_cast<u16>(generation | kLive);
        ++m_size;
        return Handle<T>::make(index, generation);
    }

    void reset()
    {
        m_slots = nullptr;
        m_generations = nullptr;
        m_capacity = 0;
        m_size = 0;
        m_free = kNoSlot;
    }

    void take(Pool& other)
    {
        m_slots = other.m_slots;
        m_generations = other.m_generations;
        m_capacity = other.m_capacity;
        m_size = other.m_size;
        m_free = other.m_free;
        other.reset();
    }

    Slot* m_slots = nullptr; // The allocation starts here.
    u16* m_generations = nullptr;
    u32 m_capacity = 0;
    u32 m_size = 0;
    u32 m_free = kNoSlot;
};

} // namespace ember
