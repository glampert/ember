// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: linear_arena.cpp
// Brief: LinearArena: one Align128 block and a cursor.
// ================================================================================================

#include "ember/engine/mem/linear_arena.hpp"
#include "ember/engine/assert.hpp"
#include "ember/engine/mem/mem.hpp"

namespace ember::mem
{

LinearArena::~LinearArena()
{
    shutdown();
}

bool LinearArena::init(usize capacity, Tag tag)
{
    EMBER_ASSERT_MSG(m_base == nullptr, "LinearArena initialized twice");

    m_base = static_cast<u8*>(try_alloc(capacity, tag, Alignment::Align128));

    if (m_base == nullptr) [[unlikely]]
    {
        return false;
    }

    m_capacity = capacity;
    m_used = 0;
    m_peak = 0;
    return true;
}

void LinearArena::shutdown()
{
    if (m_base == nullptr)
    {
        return;
    }

    free(m_base);
    m_base = nullptr;
    m_capacity = 0;
    m_used = 0;
}

void* LinearArena::alloc(usize bytes, Alignment alignment)
{
    EMBER_ASSERT_MSG(m_base != nullptr, "LinearArena used before init");

    // The base is 128-aligned, so aligning the offset aligns the address.
    const usize align = alignment_bytes(alignment);
    const usize offset = (m_used + align - 1) & ~(align - 1);

    if (offset > m_capacity || bytes > m_capacity - offset) [[unlikely]]
    {
        return nullptr;
    }

    m_used = offset + bytes;
    m_peak = m_used > m_peak ? m_used : m_peak;
    return m_base + offset;
}

} // namespace ember::mem
