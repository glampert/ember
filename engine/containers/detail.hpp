// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: detail.hpp
// Brief: Element construction, destruction and shifting shared by the containers. Each helper
//        picks the cheap path at compile time: trivially copyable types move with memcpy/memmove,
//        trivially destructible types skip destructor loops, trivially default-constructible types
//        are left uninitialized.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/types.hpp"

#include <cstring>
#include <new>
#include <type_traits>
#include <utility>

namespace ember::detail
{

// Destroys `count` live elements.
template<typename T>
void destroy_elements(T* items, u32 count)
{
    if constexpr (!std::is_trivially_destructible_v<T>)
    {
        for (u32 i = 0; i < count; ++i)
        {
            items[i].~T();
        }
    }
    else
    {
        static_cast<void>(items);
        static_cast<void>(count);
    }
}

// Default-constructs `count` elements in uninitialized storage. Trivial types stay uninitialized.
template<typename T>
void default_construct_elements(T* items, u32 count)
{
    if constexpr (!std::is_trivially_default_constructible_v<T>)
    {
        for (u32 i = 0; i < count; ++i)
        {
            ::new (static_cast<void*>(items + i)) T();
        }
    }
    else
    {
        static_cast<void>(items);
        static_cast<void>(count);
    }
}

// Copy-constructs `count` elements into uninitialized storage that does not overlap the source.
template<typename T>
void copy_construct_elements(T* destination, const T* source, u32 count)
{
    if constexpr (std::is_trivially_copyable_v<T>)
    {
        if (count != 0)
        {
            std::memcpy(static_cast<void*>(destination), static_cast<const void*>(source), sizeof(T) * count);
        }
    }
    else
    {
        for (u32 i = 0; i < count; ++i)
        {
            ::new (static_cast<void*>(destination + i)) T(source[i]);
        }
    }
}

// Move-constructs `count` elements into uninitialized storage that does not overlap the source.
// The source elements stay alive (moved-from); the caller destroys them.
template<typename T>
void move_construct_elements(T* destination, T* source, u32 count)
{
    if constexpr (std::is_trivially_copyable_v<T>)
    {
        if (count != 0)
        {
            std::memcpy(static_cast<void*>(destination), static_cast<const void*>(source), sizeof(T) * count);
        }
    }
    else
    {
        for (u32 i = 0; i < count; ++i)
        {
            ::new (static_cast<void*>(destination + i)) T(std::move(source[i]));
        }
    }
}

// Moves one element into uninitialized storage and destroys the source.
template<typename T>
void relocate_element(T* destination, T* source)
{
    if constexpr (std::is_trivially_copyable_v<T>)
    {
        std::memcpy(static_cast<void*>(destination), static_cast<const void*>(source), sizeof(T));
    }
    else
    {
        ::new (static_cast<void*>(destination)) T(std::move(*source));
        source->~T();
    }
}

// Removes the element at `index` of `count` live elements, shifting the tail down by one.
// Afterwards [0, count - 1) is live and the old last slot is uninitialized.
template<typename T>
void erase_shift(T* items, u32 index, u32 count)
{
    EMBER_ASSERT(index < count);

    if constexpr (std::is_trivially_copyable_v<T>)
    {
        std::memmove(static_cast<void*>(items + index), static_cast<const void*>(items + index + 1),
                     sizeof(T) * (count - index - 1));
    }
    else
    {
        for (u32 i = index; i + 1 < count; ++i)
        {
            items[i] = std::move(items[i + 1]);
        }

        items[count - 1].~T();
    }
}

// Opens a gap at `index` of `count` live elements (storage must have room for count + 1).
// Afterwards items[index] is uninitialized and the old [index, count) is live at [index + 1, count + 1).
template<typename T>
void open_gap(T* items, u32 index, u32 count)
{
    EMBER_ASSERT(index <= count);

    // >=, not ==: without asserts GCC would otherwise see a wrapped (count - index) memmove bound.
    if (index >= count)
    {
        return;
    }

    if constexpr (std::is_trivially_copyable_v<T>)
    {
        std::memmove(static_cast<void*>(items + index + 1), static_cast<const void*>(items + index),
                     sizeof(T) * (count - index));
    }
    else
    {
        ::new (static_cast<void*>(items + count)) T(std::move(items[count - 1]));

        for (u32 i = count - 1; i > index; --i)
        {
            items[i] = std::move(items[i - 1]);
        }

        items[index].~T();
    }
}

// Bytes for `count` elements of `element_bytes`, or false when the product overflows a usize.
inline bool array_bytes(usize element_bytes, u32 count, usize* bytes)
{
    if (element_bytes != 0 && count > static_cast<usize>(-1) / element_bytes)
    {
        return false;
    }

    *bytes = element_bytes * count;
    return true;
}

} // namespace ember::detail
