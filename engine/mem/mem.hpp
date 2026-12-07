// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: mem.hpp
// Brief: The general heap: tagged allocation, typed create/destroy, and the process lifecycle
//        hooks (enter_main, boot data, stack checks). Design in docs/architecture/core.md §3.
//
//   void* p = mem::alloc(bytes, mem::Tag::Renderer, mem::Alignment::Align64);   // fatal on OOM
//   mem::free(p);
//   auto* foo = mem::create<Foo>(mem::Tag::World, args...);   mem::destroy(foo);
//   mem::UniquePtr<Foo> owned = mem::make_unique<Foo>(mem::Tag::World, args...);
//   mem::UniquePtr<u8[]> buffer = mem::make_unique<u8[]>(mem::Tag::Fs, 32768, mem::Alignment::Align64);
//
// Rules (memory.md): every allocation names a Tag; nothing tagged is allocated before
// enter_main() (globals use DeferredObject); the main thread owns the heap (tracking builds check);
// default alignment is 8, more must be asked for (D-14).
// ================================================================================================
#pragma once

#include "ember/engine/mem/ledger.hpp"
#include "ember/engine/mem/tag.hpp"
#include "ember/engine/types.hpp"

#include <memory>
#include <new>
#include <type_traits>
#include <utility>

namespace ember::mem
{

// Fatal on failure, naming the tag and size (tracking builds log every live tag first). Zero bytes
// is a valid request and returns a unique minimal allocation.
void* alloc(usize bytes, Tag tag, Alignment alignment = kDefaultAlignment);

// Null on failure, for callers that can recover.
void* try_alloc(usize bytes, Tag tag, Alignment alignment = kDefaultAlignment);

// Null is a no-op.
void free(void* pointer);

// Constructs a T in a new allocation aligned for T.
template<typename T, typename... Args>
T* create(Tag tag, Args&&... args)
{
    void* memory = alloc(sizeof(T), tag, alignment_for<T>());
    return ::new (memory) T(std::forward<Args>(args)...);
}

// Null is a no-op.
template<typename T>
void destroy(T* object)
{
    if (object != nullptr)
    {
        object->~T();
        free(const_cast<void*>(static_cast<const volatile void*>(object)));
    }
}

template<typename T>
struct Deleter
{
    void operator()(T* object) const { destroy(object); }
};

// Arrays from make_unique<T[]>: trivial elements, so freeing is all there is to do.
template<typename T>
struct Deleter<T[]>
{
    void operator()(T* items) const { free(items); }
};

// UniquePtr<Foo> owns one object; UniquePtr<u8[]> a buffer (operator[], no size: keep the count).
template<typename T>
using UniquePtr = std::unique_ptr<T, Deleter<T>>;

template<typename T, typename... Args>
    requires(!std::is_array_v<T>)
UniquePtr<T> make_unique(Tag tag, Args&&... args)
{
    return UniquePtr<T>{ create<T>(tag, std::forward<Args>(args)...) };
}

// A buffer of `count` uninitialized elements (a stack, a DMA staging area), aligned as asked:
// unlike std::make_unique<T[]>, nothing is zeroed. Trivial element types only; an array of
// objects is an Array (containers/array.hpp). Fatal on failure, like alloc().
template<typename T>
    requires(std::is_unbounded_array_v<T> && std::is_trivially_default_constructible_v<std::remove_extent_t<T>> &&
             std::is_trivially_destructible_v<std::remove_extent_t<T>>)
UniquePtr<T> make_unique(Tag tag, usize count, Alignment alignment = alignment_for<std::remove_extent_t<T>>())
{
    using Element = std::remove_extent_t<T>;
    return UniquePtr<T>{ static_cast<Element*>(alloc(sizeof(Element) * count, tag, alignment)) };
}

// The first call of every main (game::run, the test runner). Opens the heap to tagged allocation,
// records the owner thread, reserves the arena (PC) and paints the stack (PS2 tracking builds).
EMBER_COLD_FN void enter_main();
bool main_entered();

// PS2: hands the linker's .bootdata (embedded IOP modules) to the heap once the IOP boot has
// started them, and returns its bytes. Later calls, and images without boot data, return 0.
EMBER_COLD_FN usize release_boot_data();

// PS2 tracking builds: fatal once the main stack has overflowed into its bottom 1 KiB (which sits
// right above the arena). game::run calls it every frame. A no-op elsewhere.
void check_stack();

// PS2 tracking builds: main stack bytes never touched since enter_main. 0 elsewhere.
usize stack_headroom();

} // namespace ember::mem
