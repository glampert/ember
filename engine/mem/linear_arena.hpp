// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: linear_arena.hpp
// Brief: A bump allocator over one mem::alloc block: frame scratch, load-time scratch. Allocation
//        is a pointer bump; everything is freed at once by reset(). Nothing is destroyed: hold
//        only trivially destructible data, or destroy it yourself before reset().
// ================================================================================================
#pragma once

#include "ember/engine/mem/tag.hpp"

namespace ember::mem
{

class LinearArena final
{
public:
    LinearArena() = default;
    ~LinearArena();

    LinearArena(const LinearArena&) = delete;
    LinearArena& operator=(const LinearArena&) = delete;

    // Takes one Align128 block of `capacity` bytes, charged to `tag`. Size it from the real need
    // (memory.md). Returns false when out of memory.
    bool init(usize capacity, Tag tag);
    void shutdown();

    // Null when the arena is full: the caller decides whether that is fatal.
    void* alloc(usize bytes, Alignment alignment = kDefaultAlignment);

    // Typed helper: room for `count` T, aligned for T (uninitialized).
    template<typename T>
    T* alloc_array(usize count)
    {
        return static_cast<T*>(alloc(sizeof(T) * count, alignment_for<T>()));
    }

    void reset() { m_used = 0; }

    usize used() const { return m_used; }
    usize capacity() const { return m_capacity; }
    usize peak() const { return m_peak; }
    bool is_initialized() const { return m_base != nullptr; }

private:
    u8* m_base = nullptr;
    usize m_capacity = 0;
    usize m_used = 0;
    usize m_peak = 0;
};

} // namespace ember::mem
