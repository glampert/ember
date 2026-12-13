// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: bump_allocator.hpp
// Brief: Offsets into a frame's upload buffer (vertices, staging): each allocation is aligned and
//        follows the last, and the frame's start resets them all. Pure, so the host tests check it.
// ================================================================================================
#pragma once

#include "ember/engine/assert.hpp"
#include "ember/engine/types.hpp"

namespace ember::gfx::vk
{

class BumpAllocator final
{
public:
    void reset(usize capacity)
    {
        m_capacity = capacity;
        m_used = 0;
    }

    void reset() { m_used = 0; }

    // The offset of `bytes` aligned to `alignment` (a power of two), or false when they do not fit.
    bool allocate(usize bytes, usize alignment, usize* offset)
    {
        EMBER_ASSERT(alignment != 0 && (alignment & (alignment - 1)) == 0);

        const usize start = (m_used + alignment - 1) & ~(alignment - 1);
        if (start > m_capacity || bytes > m_capacity - start)
        {
            return false;
        }

        *offset = start;
        m_used = start + bytes;
        return true;
    }

    usize used() const { return m_used; }
    usize capacity() const { return m_capacity; }

private:
    usize m_capacity = 0;
    usize m_used = 0;
};

} // namespace ember::gfx::vk
