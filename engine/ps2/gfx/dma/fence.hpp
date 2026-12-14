// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: fence.hpp
// Brief: Chain fences: chains are numbered from 1 as they are kicked, and a fence is the number of
//        the chain that carries a piece of work. Host-safe, so the unit tests check the counting.
//
// A fence is done once its chain has run to completion: a later chain was kicked (each kick waits
// for the chain before it), or the chain itself was waited for. Memory a chain REFs (a texture's
// pixels, a cooked batch) may change once its fence is done.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::gfx::dma
{

using Fence = u32;

class FenceCounter final
{
public:
    // The number the chain being built gets when it is kicked.
    Fence open() const { return m_kicked + 1; }

    bool done(Fence fence) const { return m_kicked > fence || (m_kicked == fence && !m_in_flight); }

    // A chain was kicked (the one before it had finished); the chain in flight finished.
    void kicked()
    {
        ++m_kicked;
        m_in_flight = true;
    }
    void idle() { m_in_flight = false; }

    bool in_flight() const { return m_in_flight; }
    u32 kicks() const { return m_kicked; }

private:
    u32 m_kicked = 0;
    bool m_in_flight = false;
};

} // namespace ember::gfx::dma
