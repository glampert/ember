// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: heap.cpp
// Brief: The PC process heap. Normally the same Allocator as the PS2, over one arena of
//        EMBER_MEM_ARENA_MB reserved by enter_main() (or the first allocation), so ledgers and
//        behaviour match the console. The process allocator (glfw, MoltenVK, the Vulkan loader)
//        is left alone; engine code allocates through mem:: only (ember-lint).
//
// ASan builds (EMBER_ENABLE_ASAN) allocate every mem::alloc from the system instead, so ASan sees
// overruns, use after free and leaks of individual allocations. Each block is laid out as
//
//   [padding][Header][guard: 16 bytes][user area]
//
// with the header and guard together rounded up to the request's alignment. The guard is filled
// with a pattern and, with the header, poisoned for ASan while the block is live: an underrun
// faults on the spot, and free() checks the pattern as a backstop.
// ================================================================================================

#include "ember/engine/assert.hpp"
#include "ember/engine/mem/backend.hpp"
#include "ember/engine/mem/mem.hpp"

#include <cstdlib>
#include <cstring>

#if EMBER_ENABLE_ASAN
    #include <sanitizer/asan_interface.h>
#endif // EMBER_ENABLE_ASAN

#if EMBER_PLATFORM_WINDOWS
    #include <malloc.h>
#endif // EMBER_PLATFORM_WINDOWS

namespace ember::mem
{
namespace
{

void* system_aligned_alloc(usize alignment, usize bytes)
{
#if EMBER_PLATFORM_WINDOWS
    return _aligned_malloc(bytes, alignment);
#else  // EMBER_PLATFORM_WINDOWS
    void* pointer = nullptr;
    return posix_memalign(&pointer, alignment, bytes) == 0 ? pointer : nullptr;
#endif // EMBER_PLATFORM_WINDOWS
}

#if EMBER_ENABLE_ASAN

void system_aligned_free(void* pointer)
{
    #if EMBER_PLATFORM_WINDOWS
    _aligned_free(pointer);
    #else  // EMBER_PLATFORM_WINDOWS
    std::free(pointer);
    #endif // EMBER_PLATFORM_WINDOWS
}

struct Header
{
    void* block; // what the system allocator returned
    usize requested;
    usize backing; // the system block's size
    u32 magic;
    u8 tag;
    u8 reserved[3];
};

constexpr u32 kHeaderMagic = 0xA5A5B10Cu;
constexpr u32 kFreedMagic = 0xDEADB10Cu;
constexpr usize kGuardBytes = 16;
constexpr u8 kGuardPattern = 0xFD;

constexpr usize round_up(usize value, usize alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

Header* header_of(void* user)
{
    return static_cast<Header*>(static_cast<void*>(static_cast<u8*>(user) - kGuardBytes - sizeof(Header)));
}

void* asan_alloc(usize bytes, usize alignment, u8 tag, usize* backing)
{
    // As in the other builds: a request beyond the arena cap fails.
    if (bytes > kMaxArenaBytes) [[unlikely]]
    {
        *backing = 0;
        return nullptr;
    }

    const usize align = alignment < 16 ? 16 : alignment;
    const usize prefix = round_up(sizeof(Header) + kGuardBytes, align);
    const usize total = round_up(prefix + (bytes == 0 ? 1 : bytes), align);

    u8* const block = static_cast<u8*>(system_aligned_alloc(align, total));

    if (block == nullptr) [[unlikely]]
    {
        *backing = 0;
        return nullptr;
    }

    u8* const user = block + prefix;
    Header* const header = header_of(user);
    header->block = block;
    header->requested = bytes;
    header->backing = total;
    header->magic = kHeaderMagic;
    header->tag = tag;
    std::memset(user - kGuardBytes, kGuardPattern, kGuardBytes);

    // Everything in front of the user area is off limits while the block lives.
    ASAN_POISON_MEMORY_REGION(block, prefix);

    *backing = total;
    return user;
}

Released asan_free(void* pointer)
{
    u8* const user = static_cast<u8*>(pointer);
    Header* const header = header_of(pointer);

    // The header sits in the poisoned prefix: unpoison it to read it.
    ASAN_UNPOISON_MEMORY_REGION(header, sizeof(Header) + kGuardBytes);

    if (header->magic != kHeaderMagic) [[unlikely]]
    {
        fatal_error("mem: free of %p: %s", pointer,
                    header->magic == kFreedMagic ? "double free" : "not a mem::alloc block");
    }

    const u8* const guard = user - kGuardBytes;

    for (usize i = 0; i < kGuardBytes; ++i)
    {
        if (guard[i] != kGuardPattern) [[unlikely]]
        {
            fatal_error("mem: buffer underrun %zu bytes before %p: guard byte is 0x%02X", kGuardBytes - i, pointer,
                        static_cast<u32>(guard[i]));
        }
    }

    Released released{ header->backing, header->requested, header->tag, true };
    void* const block = header->block;
    header->magic = kFreedMagic;

    ASAN_UNPOISON_MEMORY_REGION(block, static_cast<usize>(user - static_cast<u8*>(block)));
    system_aligned_free(block);
    return released;
}

#else // EMBER_ENABLE_ASAN

// Reserved once and kept for the process's life.
constinit static Allocator s_allocator;
static void* s_arena = nullptr;

EMBER_FORCEINLINE void ensure_arena()
{
    if (s_arena == nullptr) [[unlikely]]
    {
        s_arena = system_aligned_alloc(kPageBytes, kMaxArenaBytes);

        if (s_arena == nullptr || !s_allocator.init(s_arena, static_cast<u8*>(s_arena) + kMaxArenaBytes)) [[unlikely]]
        {
            fatal_error("mem: cannot reserve the %u MiB heap arena", static_cast<u32>(EMBER_MEM_ARENA_MB));
        }
    }
}

#endif // EMBER_ENABLE_ASAN

} // namespace

namespace detail
{

void* backend_alloc(usize bytes, usize alignment, u8 tag, usize* backing)
{
#if EMBER_ENABLE_ASAN
    return asan_alloc(bytes, alignment, tag, backing);
#else  // EMBER_ENABLE_ASAN
    ensure_arena();
    return s_allocator.alloc(bytes, alignment, tag, backing);
#endif // EMBER_ENABLE_ASAN
}

Released backend_free(void* pointer)
{
#if EMBER_ENABLE_ASAN
    return asan_free(pointer);
#else  // EMBER_ENABLE_ASAN
    return s_allocator.free(pointer);
#endif // EMBER_ENABLE_ASAN
}

bool backend_tier_stats([[maybe_unused]] TierStats* stats)
{
#if EMBER_ENABLE_ASAN
    return false;
#else  // EMBER_ENABLE_ASAN
    if (!s_allocator.is_initialized())
    {
        return false;
    }

    *stats = s_allocator.tier_stats();
    return true;
#endif // EMBER_ENABLE_ASAN
}

EMBER_COLD_FN void backend_enter_main()
{
#if !EMBER_ENABLE_ASAN
    ensure_arena();
#endif // !EMBER_ENABLE_ASAN
}

usize backend_arena_bytes()
{
#if EMBER_ENABLE_ASAN
    return 0;
#else  // EMBER_ENABLE_ASAN
    return s_allocator.is_initialized() ? s_allocator.tier_stats().arena_bytes : 0;
#endif // EMBER_ENABLE_ASAN
}

usize backend_held_bytes()
{
    return 0;
}

} // namespace detail

EMBER_COLD_FN usize release_boot_data()
{
    return 0; // No IOP: nothing is embedded on PC.
}

void check_stack() {}

usize stack_headroom()
{
    return 0;
}

} // namespace ember::mem
