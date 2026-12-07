// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: cmdline.cpp
// Brief: The command line queries over main()'s saved arguments (engine/sys/cmdline.hpp).
// ================================================================================================

#include "ember/engine/sys/cmdline.hpp"

#include <cstdlib>
#include <cstring>

namespace ember::sys::cmdline
{
namespace
{

// Trivially initialized: init() may run before mem::enter_main().
static int s_count = 0;
static const char* const* s_values = nullptr;

} // namespace

void init(int count, const char* const* values)
{
    s_count = values != nullptr ? count : 0;
    s_values = values;
}

int arg_count()
{
    return s_count;
}

const char* const* args()
{
    return s_values;
}

bool has_flag(const char* flag)
{
    for (int i = 0; i < s_count; ++i)
    {
        if (std::strcmp(s_values[i], flag) == 0)
        {
            return true;
        }
    }

    return false;
}

const char* flag_value(const char* flag)
{
    const char* value = nullptr;

    for (int i = 0; i + 1 < s_count; ++i)
    {
        if (std::strcmp(s_values[i], flag) == 0)
        {
            value = s_values[i + 1];
        }
    }

    return value;
}

u32 flag_u32(const char* flag, u32 fallback)
{
    const char* value = flag_value(flag);
    return value != nullptr ? static_cast<u32>(std::strtoul(value, nullptr, 10)) : fallback;
}

} // namespace ember::sys::cmdline
