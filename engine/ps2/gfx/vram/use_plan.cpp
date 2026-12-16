// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: use_plan.cpp
// Brief: A frame's texture uses in draw order, and each texture's next use.
//
// Ported from doom3-bfg-ps2: src/ps2/renderer/world_textures.cpp (LinkUses, AdvanceBatch)
// (docs/reuse.md).
// ================================================================================================

#include "ember/engine/ps2/gfx/vram/use_plan.hpp"

#include "ember/engine/assert.hpp"

namespace ember::gfx::vram
{

bool UsePlan::init(u32 max_uses, u32 max_textures, mem::Tag tag)
{
    if (!m_uses.init(max_uses, tag) || !m_next_at.init(max_uses, tag) || !m_next_use.init(max_textures, tag))
    {
        return false;
    }
    m_next_at.resize(max_uses);
    m_next_use.resize(max_textures);
    return true;
}

void UsePlan::shutdown()
{
    m_uses.shutdown();
    m_next_at.shutdown();
    m_next_use.shutdown();
    m_texture_count = 0;
    m_cursor = 0;
    m_linked = false;
}

void UsePlan::begin(u32 texture_count)
{
    EMBER_ASSERT(texture_count <= m_next_use.size());
    m_uses.clear();
    m_texture_count = texture_count;
    m_cursor = 0;
    m_linked = false;
}

bool UsePlan::add(u32 texture)
{
    EMBER_ASSERT(texture < m_texture_count && !m_linked);
    return m_uses.try_push_back(texture);
}

void UsePlan::advance()
{
    if (m_cursor >= m_uses.size())
    {
        return;
    }

    // The use now being drawn: its texture's next use is the one after it.
    ++m_cursor;
    if (m_linked && m_cursor < m_uses.size())
    {
        m_next_use[m_uses[m_cursor]] = m_next_at[m_cursor];
    }
}

u32 UsePlan::next_use(u32 texture)
{
    EMBER_ASSERT(texture < m_texture_count);
    if (!m_linked)
    {
        link();
    }
    return m_next_use[texture];
}

void UsePlan::link()
{
    const u32 count = m_uses.size();
    for (u32 texture = 0; texture < m_texture_count; ++texture)
    {
        m_next_use[texture] = kNever;
    }

    // Backwards: each use links to its texture's next, and m_next_use ends holding first uses.
    for (u32 at = count; at-- > 0;)
    {
        const u32 texture = m_uses[at];
        m_next_at[at] = m_next_use[texture];
        m_next_use[texture] = at;
    }

    // A texture's last use links past the end, to `count + first`.
    for (u32 at = 0; at < count; ++at)
    {
        if (m_next_at[at] == kNever)
        {
            m_next_at[at] = count + m_next_use[m_uses[at]];
        }
    }

    // The uses drawn so far, the cursor's included: each texture's next use is after them.
    for (u32 at = 0; at <= m_cursor && at < count; ++at)
    {
        m_next_use[m_uses[at]] = m_next_at[at];
    }

    m_linked = true;
}

} // namespace ember::gfx::vram
