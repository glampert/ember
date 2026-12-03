// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: heap.cpp
// Brief: mem::alloc/free and enter_main over the platform heap (engine/mem/backend.hpp): the
//        pre-main gate and owner-thread check (tracking builds), the ledgers, and the
//        out-of-memory report.
//
// Derived from doom3-bfg-ps2: src/ps2/system/heap.cpp.
// ================================================================================================

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/mem/backend.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/sys/thread.hpp"

namespace ember::mem
{
namespace
{

static bool s_main_entered = false;
static sys::ThreadId s_owner_thread = 0;

EMBER_FORCEINLINE void check_caller([[maybe_unused]] usize bytes, [[maybe_unused]] Tag tag)
{
#if EMBER_ENABLE_MEM_TRACKING
    if (!s_main_entered) [[unlikely]]
    {
        fatal_error("mem: %zu-byte %s allocation before main, from %p; give its global DeferredObject storage", bytes,
                    tag_name(tag), __builtin_return_address(0));
    }

    if (sys::current_thread_id() != s_owner_thread) [[unlikely]]
    {
        fatal_error("mem: heap used from thread %llu; only the main thread (%llu) may allocate",
                    sys::current_thread_id(), s_owner_thread);
    }
#endif // EMBER_ENABLE_MEM_TRACKING
}

// The failed request and every live tag, so an exhausted budget names its owners. Integer formats
// only: newlib's floating-point conversion allocates.
[[noreturn]] EMBER_COLD_FN void fail_allocation(usize bytes, Tag tag, Alignment alignment)
{
    log_ledgers("mem: out of memory");

    const Stats total = total_stats();
    const ArenaStats arena = arena_stats();
    fatal_error("mem: cannot allocate %zu bytes (tag %s, alignment %zu); live %zu backing bytes in %zu allocations, "
                "%zu C library bytes; arena %zu committed, %zu gap, %zu largest free block, %zu small free pages",
                bytes, tag_name(tag), alignment_bytes(alignment), total.backing_bytes, total.count,
                libc_stats().backing_bytes, arena.committed_bytes, arena.gap_bytes, arena.largest_free_block,
                arena.small_free_pages);
}

} // namespace

void* try_alloc(usize bytes, Tag tag, Alignment alignment)
{
    EMBER_ASSERT_MSG(tag < Tag::Count, "mem: invalid tag");
    check_caller(bytes, tag);

    usize backing = 0;
    void* pointer = detail::backend_alloc(bytes, alignment_bytes(alignment), static_cast<u8>(tag), &backing);

    if (pointer != nullptr) [[likely]]
    {
        detail::ledger().add(tag, EMBER_ENABLE_MEM_TRACKING ? bytes : backing, backing);
    }

    return pointer;
}

void* alloc(usize bytes, Tag tag, Alignment alignment)
{
    void* pointer = try_alloc(bytes, tag, alignment);

    if (pointer == nullptr) [[unlikely]]
    {
        fail_allocation(bytes, tag, alignment);
    }

    return pointer;
}

void free(void* pointer)
{
    if (pointer == nullptr)
    {
        return;
    }

    check_caller(0, Tag::Untagged);

    const Released released = detail::backend_free(pointer);

    if (!released.ok) [[unlikely]]
    {
        return; // A tracking check failed and a test's fault handler returned.
    }

#if EMBER_ENABLE_MEM_TRACKING
    if (released.tag == kLibcTag) [[unlikely]]
    {
        fatal_error("mem: mem::free of %p, a C library allocation (use free())", pointer);
    }
#endif // EMBER_ENABLE_MEM_TRACKING

    detail::ledger().remove(static_cast<Tag>(released.tag), released.requested, released.backing);
}

EMBER_COLD_FN void enter_main()
{
    if (s_main_entered)
    {
        return;
    }

    detail::backend_enter_main();

    s_owner_thread = sys::current_thread_id();
    s_main_entered = true;

    log::info(log::Channel::Mem, "Heap: %zu KiB arena%s, boot data %zu KiB, tracking %s",
              detail::backend_arena_bytes() / 1024,
              EMBER_ENABLE_ASAN ? " (unused: ASan builds allocate from malloc)" : "",
              detail::backend_held_bytes() / 1024, EMBER_ENABLE_MEM_TRACKING ? "on" : "off");
}

bool main_entered()
{
    return s_main_entered;
}

} // namespace ember::mem
