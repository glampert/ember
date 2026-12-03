// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: ring_buffer.hpp
// Brief: RingBuffer<T, N>: a FIFO in inline storage. N is a power of two, so wrapping is a mask.
//
//   RingBuffer<LogLine, 64> history;
//   history.push_overwrite(line);         // when full, drops the oldest (console history)
//   history.push_back(event);             // Debug asserts when full (D-38); try_push_back returns false
//   const Event& oldest = history.front();  history.pop_front();
//   for (const LogLine& line : history) { ... }   // oldest first
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/bits.hpp"
#include "ember/engine/containers/detail.hpp"
#include "ember/engine/types.hpp"

#include <new>
#include <type_traits>
#include <utility>

namespace ember
{

template<typename T, u32 N>
class RingBuffer final
{
    static_assert(is_power_of_two(N), "RingBuffer capacity must be a power of two");

    static constexpr u32 kMask = N - 1;

    template<bool Const>
    class Iterator final
    {
    public:
        using Buffer = std::conditional_t<Const, const RingBuffer, RingBuffer>;
        using Reference = std::conditional_t<Const, const T&, T&>;

        Iterator(Buffer* buffer, u32 index)
            : m_buffer{ buffer }
            , m_index{ index }
        {
        }

        Reference operator*() const { return (*m_buffer)[m_index]; }

        Iterator& operator++()
        {
            ++m_index;
            return *this;
        }

        bool operator==(const Iterator& other) const { return m_index == other.m_index; }

    private:
        Buffer* m_buffer;
        u32 m_index;
    };

public:
    RingBuffer() = default;

    RingBuffer(const RingBuffer& other) { copy_from(other); }
    RingBuffer(RingBuffer&& other) { move_from(other); }

    RingBuffer& operator=(const RingBuffer& other)
    {
        if (this != &other)
        {
            clear();
            copy_from(other);
        }

        return *this;
    }

    RingBuffer& operator=(RingBuffer&& other)
    {
        if (this != &other)
        {
            clear();
            move_from(other);
        }

        return *this;
    }

    ~RingBuffer()
        requires std::is_trivially_destructible_v<T>
    = default;

    ~RingBuffer()
        requires(!std::is_trivially_destructible_v<T>)
    {
        clear();
    }

    static constexpr u32 capacity() { return N; }
    u32 size() const { return m_size; }
    bool empty() const { return m_size == 0; }
    bool full() const { return m_size == N; }

    // Index 0 is the oldest element.
    T& operator[](u32 index)
    {
        EMBER_ASSERT_MSG(index < m_size, "ring buffer index %u out of range (size %u)", index, m_size);
        return slot(index);
    }

    const T& operator[](u32 index) const
    {
        EMBER_ASSERT_MSG(index < m_size, "ring buffer index %u out of range (size %u)", index, m_size);
        return const_cast<RingBuffer*>(this)->slot(index);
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
        EMBER_ASSERT_MSG(!full(), "ring buffer full (capacity %u)", N);
        T* const item = ::new (static_cast<void*>(&slot(m_size))) T(std::forward<Args>(args)...);
        ++m_size;
        return *item;
    }

    // False when full; the buffer is unchanged.
    bool try_push_back(const T& value)
    {
        if (full())
        {
            return false;
        }

        emplace_back(value);
        return true;
    }

    // Drops the oldest element when full. Returns true when it dropped one.
    bool push_overwrite(const T& value)
    {
        T copy(value); // `value` may be the element about to be dropped.
        const bool dropped = full();

        if (dropped)
        {
            pop_front();
        }

        emplace_back(std::move(copy));
        return dropped;
    }

    void pop_front()
    {
        EMBER_ASSERT_MSG(m_size != 0, "pop_front on an empty ring buffer");
        detail::destroy_elements(&slot(0), 1);
        m_first = (m_first + 1) & kMask;
        --m_size;
    }

    void pop_back()
    {
        EMBER_ASSERT_MSG(m_size != 0, "pop_back on an empty ring buffer");
        detail::destroy_elements(&slot(m_size - 1), 1);
        --m_size;
    }

    void clear()
    {
        if constexpr (!std::is_trivially_destructible_v<T>)
        {
            for (u32 i = 0; i < m_size; ++i)
            {
                slot(i).~T();
            }
        }

        m_first = 0;
        m_size = 0;
    }

    Iterator<false> begin() { return { this, 0 }; }
    Iterator<false> end() { return { this, m_size }; }
    Iterator<true> begin() const { return { this, 0 }; }
    Iterator<true> end() const { return { this, m_size }; }

private:
    T* storage() { return static_cast<T*>(static_cast<void*>(m_bytes)); }

    // The storage slot of the element `index` places after the oldest (live or not).
    T& slot(u32 index) { return storage()[(m_first + index) & kMask]; }

    void copy_from(const RingBuffer& other)
    {
        for (u32 i = 0; i < other.m_size; ++i)
        {
            ::new (static_cast<void*>(storage() + i)) T(other[i]);
        }

        m_first = 0;
        m_size = other.m_size;
    }

    // Leaves `other` empty.
    void move_from(RingBuffer& other)
    {
        for (u32 i = 0; i < other.m_size; ++i)
        {
            ::new (static_cast<void*>(storage() + i)) T(std::move(other[i]));
        }

        m_first = 0;
        m_size = other.m_size;
        other.clear();
    }

    alignas(T) u8 m_bytes[sizeof(T) * N];
    u32 m_first = 0; // Storage index of the oldest element.
    u32 m_size = 0;
};

} // namespace ember
