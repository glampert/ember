// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: fixed_string.cpp
// Brief: FixedString's printf core, shared by every capacity.
// ================================================================================================

#include "ember/engine/containers/fixed_string.hpp"

#include <cstdio>

namespace ember::detail
{

bool fixed_string_append_vformat(char* chars, u32 capacity, u16* length, const char* fmt, va_list args)
{
    const u32 used = *length;
    const u32 room = capacity - used; // Bytes left, the NUL included.
    const int written = std::vsnprintf(chars + used, room, fmt, args);

    if (written < 0) [[unlikely]]
    {
        chars[used] = '\0'; // An encoding error: keep the old text.
        return false;
    }

    if (static_cast<u32>(written) >= room)
    {
        *length = static_cast<u16>(capacity - 1); // vsnprintf cut it and wrote the NUL.
        return false;
    }

    *length = static_cast<u16>(used + static_cast<u32>(written));
    return true;
}

} // namespace ember::detail
