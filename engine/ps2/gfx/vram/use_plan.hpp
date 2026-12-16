// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: use_plan.hpp
// Brief: A frame's texture uses in draw order, and each texture's next use from the draw being
//        made (host-safe): what TextureCache asks when it must evict mid-frame. The texture whose next
//        use is furthest goes (Belady's choice: the frame's order is known before it draws).
//
//   plan.begin(texture_count);
//   plan.add(3); plan.add(7); plan.add(3); // the frame's uses, in draw order
//   ... at each draw: plan.next_use(t) for the candidates, then plan.advance();
//
// The links are built lazily, the first time next_use is asked in a frame (most frames evict
// nothing, and never walk the plan). A texture's last use links past the plan's end to its first,
// as `count + first`: a texture this frame needs no more ranks by where the next frame, assumed to
// repeat this one, first needs it. A texture the frame never uses ranks as kNever.
//
// Ported from doom3-bfg-ps2: src/ps2/renderer/world_textures.cpp (LinkUses, the next-use part of
// FurthestUse, AdvanceBatch) (docs/reuse.md).
// ================================================================================================
#pragma once

#include "ember/engine/containers/array.hpp"
#include "ember/engine/mem/tag.hpp"
#include "ember/engine/types.hpp"

namespace ember::gfx::vram
{

class UsePlan final
{
public:
    // A texture no use of the frame names: evicted before any the frame needs.
    static constexpr u32 kNever = 0xFFFFFFFFu;

    UsePlan() = default;
    UsePlan(const UsePlan&) = delete;
    UsePlan& operator=(const UsePlan&) = delete;

    bool init(u32 max_uses, u32 max_textures, mem::Tag tag);
    void shutdown();

    // A new frame: no uses, the cursor before the first.
    void begin(u32 texture_count);

    // The next use in draw order; false when the plan is full (the use is then unplanned: its
    // texture ranks as kNever until a later use names it).
    bool add(u32 texture);

    // Past the use being drawn: the cursor moves to the next one.
    void advance();

    // Where `texture` is next used after the cursor's use: an index into the plan, `count + first`
    // past the frame's end, or kNever.
    u32 next_use(u32 texture);

    u32 count() const { return m_uses.size(); }
    u32 cursor() const { return m_cursor; }

    // The texture of the use being drawn; kNever past the plan's end (draws beyond a full plan).
    u32 current() const { return m_cursor < m_uses.size() ? m_uses[m_cursor] : kNever; }
    bool linked() const { return m_linked; }

private:
    void link();

    Array<u32> m_uses;     // the texture of each use, in draw order
    Array<u32> m_next_at;  // per use: the same texture's next use (count + first past the end)
    Array<u32> m_next_use; // per texture: its next use after the cursor's
    u32 m_texture_count = 0;
    u32 m_cursor = 0; // the use being drawn
    bool m_linked = false;
};

} // namespace ember::gfx::vram
