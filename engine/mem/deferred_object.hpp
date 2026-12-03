// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: deferred_object.hpp
// Brief: Static storage for a global whose owner constructs and destroys it explicitly. The heap
//        admits no tagged allocation before mem::enter_main(), and full shutdown must free what a
//        constructor allocated, so such a global cannot be an ordinary static object.
//
//   static mem::DeferredObject<Console> s_console;
//   s_console.construct(args...);   // after enter_main, by its owner
//   s_console.object.print(...);
//   s_console.destroy();            // before the final ledger check
//
// Derived from doom3-bfg-ps2: src/ps2/deferred_object.h.
// ================================================================================================
#pragma once

#include <new>
#include <utility>

namespace ember::mem
{

// A union never constructs or destroys its variant members itself, so `object` is raw storage
// until construct() runs. constexpr construction: a DeferredObject global needs no constructor.
template<typename T>
union DeferredObject
{
    constexpr DeferredObject()
        : unused()
    {
    }
    ~DeferredObject() {}

    DeferredObject(const DeferredObject&) = delete;
    DeferredObject& operator=(const DeferredObject&) = delete;

    template<typename... Args>
    T& construct(Args&&... args)
    {
        return *::new (static_cast<void*>(&object)) T(std::forward<Args>(args)...);
    }

    void destroy() { object.~T(); }

    T object;
    char unused;
};

} // namespace ember::mem
