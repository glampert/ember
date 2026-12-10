// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: tag.hpp
// Brief: Allocation tags (one ledger each in tracking builds) and over-alignment requests.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

namespace ember::mem
{

// Every engine allocation names its owner. Untagged is global operator new (PS2), which tracking
// builds warn about. Keep tag_name() in step.
enum class Tag : u8
{
    Untagged,
    Core,
    Containers,
    Fs,
    Save,
    Input,
    Assets,
    Streaming,
    Renderer,
    DisplayList,
    Textures,
    Models,
    Animation,
    Audio,
    Video,
    World,
    Physics,
    Net,
    Debug,
    ImGui,
    Tests,
    Game,

    Count, // Not a tag.
};

constexpr u32 kTagCount = static_cast<u32>(Tag::Count);

// No tag: an out-parameter with nothing to name (ledgers_equal when only the total differs).
constexpr Tag kInvalidTag = Tag::Count;

const char* tag_name(Tag tag);

// Explicit type: no implicit integer conversions. Over-alignment must be requested (D-14):
// Vec4/Mat4 owners Align16; DMA, SIF and IPU buffers Align64 in whole 64-byte units.
enum class Alignment : u8
{
    Align8 = 8,
    Align16 = 16,
    Align64 = 64,
    Align128 = 128,
};

constexpr Alignment kDefaultAlignment = Alignment::Align8;

constexpr usize alignment_bytes(Alignment alignment)
{
    return static_cast<usize>(alignment);
}

// The smallest Alignment that satisfies alignof(T).
template<typename T>
constexpr Alignment alignment_for()
{
    static_assert(alignof(T) <= 128, "mem supports alignments up to 128");

    if constexpr (alignof(T) <= 8)
    {
        return Alignment::Align8;
    }
    else if constexpr (alignof(T) <= 16)
    {
        return Alignment::Align16;
    }
    else if constexpr (alignof(T) <= 64)
    {
        return Alignment::Align64;
    }
    else
    {
        return Alignment::Align128;
    }
}

} // namespace ember::mem
