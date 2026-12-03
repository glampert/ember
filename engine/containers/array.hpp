// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: array.hpp
// Brief: Contiguous arrays that never grow: Array<T> (heap storage, capacity fixed at init()) and
//        FixedArray<T, N> (inline storage). Both have the same members.
//
//   Array<Item> items;
//   if (!items.init(256, mem::Tag::World)) { ... }   // or Array<Item> items(256, mem::Tag::World);
//   items.push_back(item);                           // Debug asserts when full (D-38)
//   if (!items.try_push_back(item)) { ... }          // for callers that can recover
//   std::span<const Item> view = items;
//
// Elements are constructed and destroyed properly; trivial types take memcpy/memmove paths and
// resize() leaves them uninitialized. Erasing or inserting invalidates pointers past the index.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/containers/detail.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/types.hpp"

#include <new>
#include <span>
#include <type_traits>
#include <utility>

namespace ember
{
namespace detail
{

// The members Array and FixedArray share. Derived provides storage() and capacity().
template<typename Derived, typename T>
class ArrayOps
{
public:
    using ValueType = T;

    u32 size() const { return m_size; }
    bool empty() const { return m_size == 0; }
    bool full() const { return m_size == self().capacity(); }

    T* data() { return items(); }
    const T* data() const { return items(); }

    T* begin() { return items(); }
    T* end() { return items() + m_size; }
    const T* begin() const { return items(); }
    const T* end() const { return items() + m_size; }

    T& operator[](u32 index)
    {
        EMBER_ASSERT_MSG(index < m_size, "array index %u out of range (size %u)", index, m_size);
        return items()[index];
    }

    const T& operator[](u32 index) const
    {
        EMBER_ASSERT_MSG(index < m_size, "array index %u out of range (size %u)", index, m_size);
        return items()[index];
    }

    T& front() { return (*this)[0]; }
    const T& front() const { return (*this)[0]; }
    T& back() { return (*this)[m_size - 1]; }
    const T& back() const { return (*this)[m_size - 1]; }

    // Debug asserts when full; unchecked in Profile/Release (D-38).
    void push_back(const T& value) { emplace_back(value); }
    void push_back(T&& value) { emplace_back(std::move(value)); }

    template<typename... Args>
    T& emplace_back(Args&&... args)
    {
        EMBER_ASSERT_MSG(!full(), "array full (capacity %u)", self().capacity());
        T* slot = ::new (static_cast<void*>(items() + m_size)) T(std::forward<Args>(args)...);
        ++m_size;
        return *slot;
    }

    // False when full; the array is unchanged.
    bool try_push_back(const T& value)
    {
        if (full())
        {
            return false;
        }

        emplace_back(value);
        return true;
    }

    bool try_push_back(T&& value)
    {
        if (full())
        {
            return false;
        }

        emplace_back(std::move(value));
        return true;
    }

    // Copies as many of `values` as fit and returns how many it copied.
    u32 append(std::span<const T> values)
    {
        const u32 room = self().capacity() - m_size;
        const u32 count = values.size() < room ? static_cast<u32>(values.size()) : room;

        copy_construct_elements(items() + m_size, values.data(), count);
        m_size += count;
        return count;
    }

    void pop_back()
    {
        EMBER_ASSERT_MSG(m_size != 0, "pop_back on an empty array");
        --m_size;
        destroy_elements(items() + m_size, 1);
    }

    // Keeps the order: shifts every later element down.
    void erase(u32 index)
    {
        EMBER_ASSERT_MSG(index < m_size, "array erase index %u out of range (size %u)", index, m_size);
        erase_shift(items(), index, m_size);
        --m_size;
    }

    // O(1): the last element takes the erased one's place.
    void erase_swap(u32 index)
    {
        EMBER_ASSERT_MSG(index < m_size, "array erase index %u out of range (size %u)", index, m_size);
        T* const array = items();

        if (index != m_size - 1)
        {
            array[index] = std::move(array[m_size - 1]);
        }

        pop_back();
    }

    // Inserts before `index` (index == size() appends). `value` is taken by value so it may be an
    // element of this array. Debug asserts when full.
    void insert(u32 index, T value)
    {
        EMBER_ASSERT_MSG(index <= m_size, "array insert index %u out of range (size %u)", index, m_size);
        EMBER_ASSERT_MSG(!full(), "array full (capacity %u)", self().capacity());

        open_gap(items(), index, m_size);
        ::new (static_cast<void*>(items() + index)) T(std::move(value));
        ++m_size;
    }

    // Grows by default construction (trivial types stay uninitialized) or shrinks by destruction.
    void resize(u32 size)
    {
        EMBER_ASSERT_MSG(size <= self().capacity(), "array resize to %u past capacity %u", size, self().capacity());

        if (size > m_size)
        {
            default_construct_elements(items() + m_size, size - m_size);
        }
        else
        {
            destroy_elements(items() + size, m_size - size);
        }

        m_size = size;
    }

    void clear()
    {
        destroy_elements(items(), m_size);
        m_size = 0;
    }

    // Linear search; nullptr when absent.
    T* find(const T& value)
    {
        for (T& item : *this)
        {
            if (item == value)
            {
                return &item;
            }
        }

        return nullptr;
    }

    const T* find(const T& value) const { return const_cast<ArrayOps*>(this)->find(value); }

    bool contains(const T& value) const { return find(value) != nullptr; }

protected:
    ArrayOps() = default;

    Derived& self() { return static_cast<Derived&>(*this); }
    const Derived& self() const { return static_cast<const Derived&>(*this); }

    T* items() { return self().storage(); }
    const T* items() const { return const_cast<ArrayOps*>(this)->self().storage(); }

    u32 m_size = 0;
};

} // namespace detail

// Heap storage from mem::alloc, capacity fixed at init(). Move-only.
template<typename T>
class Array final : public detail::ArrayOps<Array<T>, T>
{
public:
    Array() = default;

    // init() that treats out of memory as fatal, like mem::alloc.
    Array(u32 capacity, mem::Tag tag)
    {
        if (!init(capacity, tag)) [[unlikely]]
        {
            fatal_error("Array: out of memory for %u elements of %zu bytes (tag %s)", capacity, sizeof(T),
                        mem::tag_name(tag));
        }
    }

    ~Array() { shutdown(); }

    Array(const Array&) = delete;
    Array& operator=(const Array&) = delete;

    Array(Array&& other)
        : m_items{ std::exchange(other.m_items, nullptr) }
        , m_capacity{ std::exchange(other.m_capacity, 0u) }
    {
        this->m_size = std::exchange(other.m_size, 0u);
    }

    Array& operator=(Array&& other)
    {
        if (this != &other)
        {
            shutdown();
            m_items = std::exchange(other.m_items, nullptr);
            m_capacity = std::exchange(other.m_capacity, 0u);
            this->m_size = std::exchange(other.m_size, 0u);
        }

        return *this;
    }

    // Allocates room for `capacity` elements charged to `tag`. False when out of memory (or when
    // the byte size overflows); the array stays uninitialized.
    bool init(u32 capacity, mem::Tag tag)
    {
        EMBER_ASSERT_MSG(m_items == nullptr, "Array initialized twice");
        EMBER_ASSERT_MSG(capacity != 0, "Array with no capacity");

        usize bytes = 0;

        if (!detail::array_bytes(sizeof(T), capacity, &bytes))
        {
            return false;
        }

        m_items = static_cast<T*>(mem::try_alloc(bytes, tag, mem::alignment_for<T>()));

        if (m_items == nullptr)
        {
            return false;
        }

        m_capacity = capacity;
        return true;
    }

    // Destroys every element and frees the storage. Safe to call twice.
    void shutdown()
    {
        if (m_items != nullptr)
        {
            this->clear();
            mem::free(m_items);
            m_items = nullptr;
            m_capacity = 0;
        }
    }

    bool is_initialized() const { return m_items != nullptr; }
    u32 capacity() const { return m_capacity; }

private:
    friend class detail::ArrayOps<Array<T>, T>;

    T* storage() { return m_items; }

    T* m_items = nullptr;
    u32 m_capacity = 0;
};

// Inline storage for N elements; no heap. Copies and moves element by element (only the live
// ones), and is trivially destructible when T is.
template<typename T, u32 N>
class FixedArray final : public detail::ArrayOps<FixedArray<T, N>, T>
{
    static_assert(N > 0, "FixedArray needs a capacity");

    using Base = detail::ArrayOps<FixedArray<T, N>, T>;

public:
    FixedArray() = default;

    FixedArray(const FixedArray& other)
        : Base{}
    {
        copy_from(other);
    }

    FixedArray(FixedArray&& other)
        : Base{}
    {
        move_from(other);
    }

    FixedArray& operator=(const FixedArray& other)
    {
        if (this != &other)
        {
            this->clear();
            copy_from(other);
        }

        return *this;
    }

    FixedArray& operator=(FixedArray&& other)
    {
        if (this != &other)
        {
            this->clear();
            move_from(other);
        }

        return *this;
    }

    ~FixedArray()
        requires std::is_trivially_destructible_v<T>
    = default;

    ~FixedArray()
        requires(!std::is_trivially_destructible_v<T>)
    {
        this->clear();
    }

    static constexpr u32 capacity() { return N; }

private:
    friend Base;

    T* storage() { return static_cast<T*>(static_cast<void*>(m_bytes)); }

    void copy_from(const FixedArray& other)
    {
        detail::copy_construct_elements(storage(), other.data(), other.size());
        this->m_size = other.size();
    }

    // Leaves `other` empty.
    void move_from(FixedArray& other)
    {
        detail::move_construct_elements(storage(), other.data(), other.size());
        this->m_size = other.size();
        other.clear();
    }

    alignas(T) u8 m_bytes[sizeof(T) * N];
};

} // namespace ember
