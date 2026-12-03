// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: heap.cpp
// Brief: The PS2 process heap: one Allocator over all of sbrk's memory, taken in crt0's
//        _ps2sdk_memory_init hook before libcglue or any constructor runs. Every operator new and
//        delete form and every C library allocation entry point (newlib's reentrant _r variants
//        included, so none of newlib's malloc objects are linked) share it (D-34).
//
// Arena layout (core.md §3.1): the linker's .bootdata (embedded IOP modules, engine/ps2/linkfile.ld)
// is the first page past _end; the arena starts on it and holds it as its first block until
// release_boot_data(). The main stack sits right above the arena's top: tracking builds paint it
// in enter_main() and check_stack() fails once an overflow reaches its bottom 1 KiB.
//
// Derived from doom3-bfg-ps2: src/ps2/system/heap.cpp.
// ================================================================================================

#include "ember/engine/mem/backend.hpp"
#include "ember/engine/mem/mem.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"

#include <kernel.h>
#include <malloc.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

// The linker script's boot data and the main stack size (-Wl,--defsym=_stack_size, cmake).
extern "C" ember::u8 _boot_data_start[];
extern "C" ember::u8 _boot_data_end[];
extern "C" ember::u8 _stack_size[];

namespace ember::mem
{
namespace
{

// Constant-initialized: ready before _ps2sdk_memory_init runs, with no destructor.
constinit static Allocator s_allocator;
static usize s_held_bytes = 0;

// The stack's lowest address (the arena's end), recorded by _ps2sdk_memory_init.
static usize s_stack_bottom = 0;

#if EMBER_ENABLE_MEM_TRACKING
// The paint enter_main() writes below the live frames. The guard is the stack's bottom 1 KiB: an
// overflow past it reaches the arena.
constexpr u32 kStackPattern = 0x57AC57ACu;
constexpr usize kStackGuardBytes = 1024;

static bool s_untagged_warned = false;

usize stack_bytes()
{
    return reinterpret_cast<usize>(_stack_size);
}
#endif // EMBER_ENABLE_MEM_TRACKING

// The lowest set bit of the size rounded up to 4, capped at 16: enough for any T whose size it
// is, since alignof(T) divides sizeof(T).
usize natural_alignment(usize size)
{
    const usize rounded = (size + 3) & ~usize{ 3 };
    const usize low_bit = rounded & (usize{ 0 } - rounded);

    if (low_bit == 0)
    {
        return 4;
    }

    return low_bit > kGranule ? usize{ kGranule } : low_bit;
}

// C callers allocate header-plus-payload structs, so 8 is the floor.
usize libc_alignment(usize size, usize alignment)
{
    const usize natural = natural_alignment(size);
    const usize effective = alignment > natural ? alignment : natural;
    return effective < 8 ? 8 : effective;
}

void* libc_alloc(usize size, usize alignment)
{
    if ((alignment & (alignment - 1)) != 0) [[unlikely]]
    {
        errno = EINVAL;
        return nullptr;
    }

    usize backing = 0;
    void* pointer = s_allocator.alloc(size, libc_alignment(size, alignment), kLibcTag, &backing);

    if (pointer == nullptr) [[unlikely]]
    {
        errno = ENOMEM;
        return nullptr;
    }

    detail::ledger().add_libc(EMBER_ENABLE_MEM_TRACKING ? size : backing, backing);
    return pointer;
}

void libc_free(void* pointer)
{
    if (pointer == nullptr)
    {
        return;
    }

    const Released released = s_allocator.free(pointer);

    if (!released.ok) [[unlikely]]
    {
        return;
    }

#if EMBER_ENABLE_MEM_TRACKING
    if (released.tag != kLibcTag) [[unlikely]]
    {
        fatal_error("mem: free() of %p, a %s heap allocation (use mem::free)", pointer,
                    tag_name(static_cast<Tag>(released.tag)));
    }
#endif // EMBER_ENABLE_MEM_TRACKING

    detail::ledger().remove_libc(released.requested, released.backing);
}

void* libc_realloc(void* pointer, usize size)
{
    if (pointer == nullptr)
    {
        return libc_alloc(size, 8);
    }

    if (size == 0)
    {
        libc_free(pointer);
        return nullptr;
    }

    u8 tag = 0;
    usize old_requested = 0;

    if (!s_allocator.tracking(pointer, &tag, &old_requested)) [[unlikely]]
    {
        errno = EINVAL;
        return nullptr;
    }

#if EMBER_ENABLE_MEM_TRACKING
    if (tag != kLibcTag) [[unlikely]]
    {
        fatal_error("mem: realloc() of %p, a %s heap allocation", pointer, tag_name(static_cast<Tag>(tag)));
    }
#endif // EMBER_ENABLE_MEM_TRACKING

    usize old_backing = 0;
    usize new_backing = 0;
    void* moved = s_allocator.realloc(pointer, size, libc_alignment(size, 8), kLibcTag, &old_backing, &new_backing);

    if (moved == nullptr) [[unlikely]]
    {
        errno = ENOMEM;
        return nullptr;
    }

#if EMBER_ENABLE_MEM_TRACKING
    detail::ledger().remove_libc(old_requested, old_backing);
    detail::ledger().add_libc(size, new_backing);
#else  // EMBER_ENABLE_MEM_TRACKING
    detail::ledger().remove_libc(old_backing, old_backing);
    detail::ledger().add_libc(new_backing, new_backing);
#endif // EMBER_ENABLE_MEM_TRACKING

    return moved;
}

void* libc_calloc(usize count, usize size)
{
    if (size != 0 && count > static_cast<usize>(-1) / size) [[unlikely]]
    {
        errno = ENOMEM;
        return nullptr;
    }

    void* pointer = libc_alloc(count * size, 8);

    if (pointer != nullptr) [[likely]]
    {
        std::memset(pointer, 0, count * size);
    }

    return pointer;
}

usize libc_usable_size(void* pointer)
{
    return pointer == nullptr ? 0 : s_allocator.usable_size(pointer);
}

// operator new: global C++ allocations are Tag::Untagged. Engine code allocates with a tag
// (ember-lint), so tracking builds name the first untagged caller once.
Alignment untagged_alignment(usize alignment)
{
    if (alignment <= 8)
    {
        return Alignment::Align8;
    }

    if (alignment <= 16)
    {
        return Alignment::Align16;
    }

    if (alignment <= 64)
    {
        return Alignment::Align64;
    }

    if (alignment > 128) [[unlikely]]
    {
        fatal_error("mem: operator new with alignment %zu (at most 128)", alignment);
    }

    return Alignment::Align128;
}

EMBER_FORCEINLINE void note_untagged([[maybe_unused]] usize size, [[maybe_unused]] const void* caller)
{
    EMBER_ASSERT_MSG(size != 0, "operator new of zero bytes");

#if EMBER_ENABLE_MEM_TRACKING
    if (!s_untagged_warned) [[unlikely]]
    {
        s_untagged_warned = true;
        log::warning(log::Channel::Mem, "untagged operator new of %zu bytes from %p; engine code uses mem::create",
                     size, caller);
    }
#endif // EMBER_ENABLE_MEM_TRACKING
}

} // namespace

namespace detail
{

void* backend_alloc(usize bytes, usize alignment, u8 tag, usize* backing)
{
    return s_allocator.alloc(bytes, alignment, tag, backing);
}

Released backend_free(void* pointer)
{
    return s_allocator.free(pointer);
}

bool backend_tier_stats(TierStats* stats)
{
    if (!s_allocator.is_initialized())
    {
        return false;
    }

    *stats = s_allocator.tier_stats();
    return true;
}

EMBER_COLD_FN void backend_enter_main()
{
    if (!s_allocator.is_initialized()) [[unlikely]]
    {
        fatal_error("mem: the heap did not initialize in _ps2sdk_memory_init (boot data misplaced or no memory)");
    }

#if EMBER_ENABLE_MEM_TRACKING
    // Paint up to 2 KiB below this frame; main and crt0 sit above it.
    const usize live = reinterpret_cast<usize>(__builtin_frame_address(0)) - 2048;
    volatile u32* word = reinterpret_cast<volatile u32*>(s_stack_bottom);

    for (usize address = s_stack_bottom; address < live; address += 4)
    {
        *word++ = kStackPattern;
    }
#endif // EMBER_ENABLE_MEM_TRACKING
}

usize backend_arena_bytes()
{
    return s_allocator.is_initialized() ? s_allocator.tier_stats().arena_bytes : 0;
}

usize backend_held_bytes()
{
    return s_held_bytes;
}

} // namespace detail

EMBER_COLD_FN usize release_boot_data()
{
    s_held_bytes = 0;
    return s_allocator.release_held();
}

void check_stack()
{
#if EMBER_ENABLE_MEM_TRACKING
    const volatile u32* words = reinterpret_cast<const volatile u32*>(s_stack_bottom);

    for (usize word = 0; word < kStackGuardBytes / 4; ++word)
    {
        if (words[word] != kStackPattern) [[unlikely]]
        {
            fatal_error(
                "mem: the main stack (%zu bytes) overflowed into its bottom guard at %p; the arena below it is corrupt",
                stack_bytes(), static_cast<const volatile void*>(words + word));
        }
    }
#endif // EMBER_ENABLE_MEM_TRACKING
}

usize stack_headroom()
{
#if EMBER_ENABLE_MEM_TRACKING
    const volatile u32* words = reinterpret_cast<const volatile u32*>(s_stack_bottom);
    usize untouched = 0;

    while (untouched < stack_bytes() / 4 && words[untouched] == kStackPattern)
    {
        ++untouched;
    }

    return untouched * 4;
#else  // EMBER_ENABLE_MEM_TRACKING
    return 0;
#endif // EMBER_ENABLE_MEM_TRACKING
}

} // namespace ember::mem

// ------------------------------------------------------------------------------------------------
// The land grab
// ------------------------------------------------------------------------------------------------

// crt0 calls this weak hook right after SetupHeap, before libcglue's startup and every global
// constructor. All of sbrk's range goes to the allocator, so any later sbrk caller fails.
extern "C" void _ps2sdk_memory_init()
{
    using namespace ember;

    void* begin = sbrk(0);
    const isize bytes = static_cast<u8*>(EndOfHeap()) - static_cast<u8*>(begin);
    const usize held_bytes = static_cast<usize>(_boot_data_end - _boot_data_start);

    mem::s_stack_bottom = reinterpret_cast<usize>(EndOfHeap());

    // The arena starts on the boot data, which then holds its first block. A layout that put it
    // anywhere else leaves the heap uninitialized, and enter_main() fails by name.
    void* arena = held_bytes != 0 ? static_cast<void*>(_boot_data_start) : begin;
    const bool placed = held_bytes == 0 || (_boot_data_start >= static_cast<u8*>(begin) &&
                                            _boot_data_start - static_cast<u8*>(begin) < 4096);

    if (placed && bytes > 0 && sbrk(bytes) == begin) [[likely]]
    {
        if (mem::s_allocator.init(arena, static_cast<u8*>(begin) + bytes, held_bytes))
        {
            mem::s_held_bytes = held_bytes;
        }
    }
}

// ------------------------------------------------------------------------------------------------
// operator new and delete
// ------------------------------------------------------------------------------------------------

// Standard, sized, nothrow and over-aligned forms share one ledger (Tag::Untagged).
void* operator new(std::size_t size)
{
    ember::mem::note_untagged(size, __builtin_return_address(0));
    return ember::mem::alloc(size, ember::mem::Tag::Untagged);
}

void* operator new[](std::size_t size)
{
    ember::mem::note_untagged(size, __builtin_return_address(0));
    return ember::mem::alloc(size, ember::mem::Tag::Untagged);
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept
{
    ember::mem::note_untagged(size, __builtin_return_address(0));
    return ember::mem::try_alloc(size, ember::mem::Tag::Untagged);
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept
{
    ember::mem::note_untagged(size, __builtin_return_address(0));
    return ember::mem::try_alloc(size, ember::mem::Tag::Untagged);
}

void* operator new(std::size_t size, std::align_val_t alignment)
{
    ember::mem::note_untagged(size, __builtin_return_address(0));
    return ember::mem::alloc(size, ember::mem::Tag::Untagged,
                             ember::mem::untagged_alignment(static_cast<std::size_t>(alignment)));
}

void* operator new[](std::size_t size, std::align_val_t alignment)
{
    ember::mem::note_untagged(size, __builtin_return_address(0));
    return ember::mem::alloc(size, ember::mem::Tag::Untagged,
                             ember::mem::untagged_alignment(static_cast<std::size_t>(alignment)));
}

void* operator new(std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    ember::mem::note_untagged(size, __builtin_return_address(0));
    return ember::mem::try_alloc(size, ember::mem::Tag::Untagged,
                                 ember::mem::untagged_alignment(static_cast<std::size_t>(alignment)));
}

void* operator new[](std::size_t size, std::align_val_t alignment, const std::nothrow_t&) noexcept
{
    ember::mem::note_untagged(size, __builtin_return_address(0));
    return ember::mem::try_alloc(size, ember::mem::Tag::Untagged,
                                 ember::mem::untagged_alignment(static_cast<std::size_t>(alignment)));
}

void operator delete(void* pointer) noexcept
{
    ember::mem::free(pointer);
}

void operator delete[](void* pointer) noexcept
{
    ember::mem::free(pointer);
}

void operator delete(void* pointer, std::size_t) noexcept
{
    ember::mem::free(pointer);
}

void operator delete[](void* pointer, std::size_t) noexcept
{
    ember::mem::free(pointer);
}

void operator delete(void* pointer, const std::nothrow_t&) noexcept
{
    ember::mem::free(pointer);
}

void operator delete[](void* pointer, const std::nothrow_t&) noexcept
{
    ember::mem::free(pointer);
}

void operator delete(void* pointer, std::align_val_t) noexcept
{
    ember::mem::free(pointer);
}

void operator delete[](void* pointer, std::align_val_t) noexcept
{
    ember::mem::free(pointer);
}

void operator delete(void* pointer, std::size_t, std::align_val_t) noexcept
{
    ember::mem::free(pointer);
}

void operator delete[](void* pointer, std::size_t, std::align_val_t) noexcept
{
    ember::mem::free(pointer);
}

void operator delete(void* pointer, std::align_val_t, const std::nothrow_t&) noexcept
{
    ember::mem::free(pointer);
}

void operator delete[](void* pointer, std::align_val_t, const std::nothrow_t&) noexcept
{
    ember::mem::free(pointer);
}

// ------------------------------------------------------------------------------------------------
// The C library
// ------------------------------------------------------------------------------------------------

// Every symbol of newlib's allocator objects (libc.a: malloc.o, mallocr.o, freer.o, callocr.o,
// reallocr.o, reallocf.o, malign*.o, valloc*.o, pvallocr.o, msize*.o, mallinfor.o, malloptr.o,
// mallstatsr.o, mstats.o, mtrim.o, cfreer.o, aligned_alloc.o): defining them all keeps those
// objects, and newlib's own heap, out of the link. Checked with nm on every PS2 ELF.
extern "C"
{
    void* malloc(size_t size)
    {
        return ember::mem::libc_alloc(size, 8);
    }

    void free(void* pointer)
    {
        ember::mem::libc_free(pointer);
    }

    void* calloc(size_t count, size_t size)
    {
        return ember::mem::libc_calloc(count, size);
    }

    void* realloc(void* pointer, size_t size)
    {
        return ember::mem::libc_realloc(pointer, size);
    }

    void* reallocf(void* pointer, size_t size)
    {
        void* moved = ember::mem::libc_realloc(pointer, size);

        if (moved == nullptr && size != 0)
        {
            ember::mem::libc_free(pointer);
        }

        return moved;
    }

    void* memalign(size_t alignment, size_t size)
    {
        return ember::mem::libc_alloc(size, alignment);
    }

    void* aligned_alloc(size_t alignment, size_t size)
    {
        return ember::mem::libc_alloc(size, alignment);
    }

    int posix_memalign(void** result, size_t alignment, size_t size)
    {
        if (alignment < sizeof(void*) || (alignment & (alignment - 1)) != 0)
        {
            return EINVAL;
        }

        void* pointer = ember::mem::libc_alloc(size, alignment);

        if (pointer == nullptr) [[unlikely]]
        {
            return ENOMEM;
        }

        *result = pointer;
        return 0;
    }

    void* valloc(size_t size)
    {
        return ember::mem::libc_alloc(size, ember::mem::kPageBytes);
    }

    void* pvalloc(size_t size)
    {
        return ember::mem::libc_alloc((size + ember::mem::kPageBytes - 1) &
                                          ~static_cast<size_t>(ember::mem::kPageBytes - 1),
                                      ember::mem::kPageBytes);
    }

    void cfree(void* pointer)
    {
        ember::mem::libc_free(pointer);
    }

    size_t malloc_usable_size(void* pointer)
    {
        return ember::mem::libc_usable_size(pointer);
    }

    int malloc_trim(size_t)
    {
        return 0; // Nothing to give back: the arena owns all of sbrk's range.
    }

    struct mallinfo mallinfo(void)
    {
        const ember::mem::ArenaStats arena = ember::mem::arena_stats();
        struct mallinfo info{};
        info.arena = arena.committed_bytes;
        info.uordblks = arena.used_bytes;
        info.fordblks = arena.committed_bytes > arena.used_bytes ? arena.committed_bytes - arena.used_bytes : 0;
        return info;
    }

    void malloc_stats(void)
    {
        ember::mem::log_ledgers("malloc_stats");
    }

    int mallopt(int, int)
    {
        return 0; // No tunables.
    }

    void mstats(char*)
    {
        ember::mem::log_ledgers("mstats");
    }

    void* _malloc_r(_reent*, size_t size)
    {
        return ember::mem::libc_alloc(size, 8);
    }

    void _free_r(_reent*, void* pointer)
    {
        ember::mem::libc_free(pointer);
    }

    void* _calloc_r(_reent*, size_t count, size_t size)
    {
        return ember::mem::libc_calloc(count, size);
    }

    void* _realloc_r(_reent*, void* pointer, size_t size)
    {
        return ember::mem::libc_realloc(pointer, size);
    }

    void* _reallocf_r(_reent*, void* pointer, size_t size)
    {
        return reallocf(pointer, size);
    }

    void* _memalign_r(_reent*, size_t alignment, size_t size)
    {
        return ember::mem::libc_alloc(size, alignment);
    }

    void* _valloc_r(_reent*, size_t size)
    {
        return valloc(size);
    }

    void* _pvalloc_r(_reent*, size_t size)
    {
        return pvalloc(size);
    }

    size_t _malloc_usable_size_r(_reent*, void* pointer)
    {
        return ember::mem::libc_usable_size(pointer);
    }

    int _malloc_trim_r(_reent*, size_t pad)
    {
        return malloc_trim(pad);
    }

    struct mallinfo _mallinfo_r(_reent*)
    {
        return mallinfo();
    }

    void _malloc_stats_r(_reent*)
    {
        malloc_stats();
    }

    int _mallopt_r(_reent*, int parameter, int value)
    {
        return mallopt(parameter, value);
    }

    void _mstats_r(_reent*, char* text)
    {
        mstats(text);
    }
} // extern "C"
