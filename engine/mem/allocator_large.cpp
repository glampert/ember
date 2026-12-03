// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: allocator_large.cpp
// Brief: The large tier: a two-level segregated-fit heap (TLSF) of boundary-tagged blocks. Its free
//        top block always merges back into the gap, so the small tier can use that memory too.
//
// Derived from doom3-bfg-ps2: src/ps2/system/heap_large.cpp.
// ================================================================================================

#include "ember/engine/bits.hpp"
#include "ember/engine/mem/allocator.hpp"

namespace ember::mem
{
namespace
{

constexpr u32 kFree = kBlockFree;
constexpr u32 kPrevFree = kBlockPrevFree;
constexpr u32 kFlagMask = kGranule - 1;

// A free block's two links sit 8 bytes in: the payload's start without tracking, the header's
// unused tracking fields with it. Either way 16 bytes hold a free block, so any remainder of a
// split (a multiple of 16) can be one, and a block's size is always what its request rounds to.
constexpr u32 kLinksOffset = 8;
constexpr u32 kMinBlockBytes = kGranule;

// What tracking builds poison in a free block: everything past its links.
constexpr u32 kPoisonOffset = kLinksOffset + 8;

static_assert(kBlockHeaderBytes <= kPoisonOffset && kPoisonOffset == kMinBlockBytes);

// Blocks start this far into the arena so that every payload is 16-aligned.
constexpr u32 kFirstBlock = (kGranule - kBlockHeaderBytes % kGranule) % kGranule;

struct FreeLinks
{
    u32 next;
    u32 prev;
};

u32 block_bytes_for(usize size)
{
    const u32 bytes = static_cast<u32>((size + kBlockHeaderBytes + kGranule - 1) & ~static_cast<usize>(kGranule - 1));
    return bytes < kMinBlockBytes ? kMinBlockBytes : bytes;
}

// Exact 16-byte bins below 256; above, sixteen bins per power of two.
void mapping(u32 bytes, u32* first_level, u32* second_level)
{
    if (bytes < 256)
    {
        *first_level = 0;
        *second_level = bytes >> 4;
        return;
    }

    const u32 top = highest_bit_index(bytes);
    *first_level = top - 7;
    *second_level = (bytes >> (top - 4)) ^ 16u;
}

// Rounds up to the next bin's start, so any block found in a bin at or above it is big enough.
void mapping_search(u32 bytes, u32* first_level, u32* second_level)
{
    if (bytes >= 256)
    {
        const u32 top = highest_bit_index(bytes);
        bytes += (1u << (top - 4)) - 1;
    }

    mapping(bytes, first_level, second_level);
}

FreeLinks* links_of(BlockHeader* block)
{
    return static_cast<FreeLinks*>(static_cast<void*>(reinterpret_cast<u8*>(block) + kLinksOffset));
}

#if EMBER_ENABLE_MEM_TRACKING
void fill(void* memory, usize bytes, u32 pattern)
{
    u32* const words = static_cast<u32*>(memory);

    for (usize word = 0; word < bytes / 4; ++word)
    {
        words[word] = pattern;
    }
}
#endif // EMBER_ENABLE_MEM_TRACKING

} // namespace

EMBER_COLD_FN void Allocator::init_large()
{
    m_large = LargeState{};

    for (auto& level : m_large.heads)
    {
        for (u32& head : level)
        {
            head = kNoBlock;
        }
    }

    m_large.begin = kFirstBlock;
    m_large_top = kFirstBlock;
}

// The empty tier's first block, as a used one covering the arena's first `held_bytes` without
// touching them: its payload starts one granule in, so its header takes the bytes before that.
EMBER_COLD_FN bool Allocator::hold_first(u32 held_bytes)
{
    static_assert(kFirstBlock + kBlockHeaderBytes == kGranule);

    const u32 block_bytes = block_bytes_for(held_bytes - kGranule);
    const u32 offset = extend(block_bytes);

    if (offset != kFirstBlock) [[unlikely]]
    {
        return false;
    }

#if EMBER_ENABLE_MEM_TRACKING
    BlockHeader* block = block_at(offset);
    block->requested = block_bytes - kBlockHeaderBytes;
    block->tag = 0;
    block->magic = kBlockMagic;
#endif // EMBER_ENABLE_MEM_TRACKING

    m_held_block_bytes = block_bytes;
    return true;
}

BlockHeader* Allocator::block_at(u32 offset) const
{
    return reinterpret_cast<BlockHeader*>(m_base + offset);
}

u32 Allocator::block_size(u32 offset) const
{
    return block_at(offset)->size_flags & ~kFlagMask;
}

void Allocator::insert_free(u32 offset)
{
    BlockHeader* block = block_at(offset);
    u32 first_level;
    u32 second_level;
    mapping(block->size_flags & ~kFlagMask, &first_level, &second_level);

    FreeLinks* links = links_of(block);
    const u32 head = m_large.heads[first_level][second_level];
    links->next = head;
    links->prev = kNoBlock;

    if (head != kNoBlock)
    {
        links_of(block_at(head))->prev = offset;
    }

    m_large.heads[first_level][second_level] = offset;
    m_large.first_level_map |= 1u << first_level;
    m_large.second_level_map[first_level] |= 1u << second_level;
    m_large.free_bytes += block->size_flags & ~kFlagMask;
}

void Allocator::remove_free(u32 offset)
{
    BlockHeader* block = block_at(offset);
    u32 first_level;
    u32 second_level;
    mapping(block->size_flags & ~kFlagMask, &first_level, &second_level);

    const FreeLinks* links = links_of(block);

    if (links->next != kNoBlock)
    {
        links_of(block_at(links->next))->prev = links->prev;
    }

    if (links->prev != kNoBlock)
    {
        links_of(block_at(links->prev))->next = links->next;
    }
    else
    {
        m_large.heads[first_level][second_level] = links->next;

        if (links->next == kNoBlock)
        {
            m_large.second_level_map[first_level] &= ~(1u << second_level);

            if (m_large.second_level_map[first_level] == 0)
            {
                m_large.first_level_map &= ~(1u << first_level);
            }
        }
    }

    m_large.free_bytes -= block->size_flags & ~kFlagMask;
}

u32 Allocator::find_free(u32 block_bytes)
{
    u32 first_level;
    u32 second_level;
    mapping_search(block_bytes, &first_level, &second_level);

    if (first_level >= kFirstLevelCount)
    {
        return kNoBlock;
    }

    u32 second_map = m_large.second_level_map[first_level] & (~0u << second_level);

    if (second_map == 0)
    {
        const u32 first_map = first_level + 1 < 32 ? m_large.first_level_map & (~0u << (first_level + 1)) : 0;

        if (first_map == 0)
        {
            return kNoBlock;
        }

        first_level = count_trailing_zeros(first_map);
        second_map = m_large.second_level_map[first_level];
    }

    second_level = count_trailing_zeros(second_map);
    const u32 offset = m_large.heads[first_level][second_level];
    remove_free(offset);
    return offset;
}

bool Allocator::grow_large(u32 bytes)
{
    if (m_small_low - m_large_top < bytes)
    {
        return false;
    }

    m_large_top += bytes;
    update_peak();
    return true;
}

// A new used block on top of the large tier, taken from the gap. The top block is always used: a
// free one merges into the gap.
u32 Allocator::extend(u32 block_bytes)
{
    const u32 offset = m_large_top;

    if (!grow_large(block_bytes))
    {
        return kNoBlock;
    }

    BlockHeader* block = block_at(offset);
    block->prev_phys = m_large.last;
    block->size_flags = block_bytes;
    m_large.last = offset;
    return offset;
}

// Clears the free flag of a block just taken from a bin, and the next block's record of it.
void Allocator::mark_used(u32 offset)
{
    BlockHeader* block = block_at(offset);
    block->size_flags &= ~kFree;
    const u32 next = offset + (block->size_flags & ~kFlagMask);

    if (next < m_large_top)
    {
        block_at(next)->size_flags &= ~kPrevFree;
    }
}

// Frees a block: merges it with free neighbours, then returns it to the gap if it is on top or
// files it in its bin.
void Allocator::release_block(u32 offset)
{
    BlockHeader* block = block_at(offset);
    u32 bytes = block->size_flags & ~kFlagMask;
    u32 next = offset + bytes;

    if (next < m_large_top && (block_at(next)->size_flags & kFree) != 0)
    {
        remove_free(next);
        bytes += block_size(next);

        if (m_large.last == next)
        {
            m_large.last = offset;
        }

        next = offset + bytes;
    }

    if ((block->size_flags & kPrevFree) != 0)
    {
        const u32 prev = block->prev_phys;
        remove_free(prev);
        bytes += block_size(prev);

        if (m_large.last == offset)
        {
            m_large.last = prev;
        }

        offset = prev;
        block = block_at(prev);
    }

#if EMBER_ENABLE_MEM_TRACKING
    // Merged headers sit inside the block now; poison everything past the links.
    fill(reinterpret_cast<u8*>(block) + kPoisonOffset, bytes - kPoisonOffset, kFreedPattern);
    block->magic = 0;
#endif // EMBER_ENABLE_MEM_TRACKING

    if (next >= m_large_top)
    {
        // The top block goes back to the gap; the block below it is used.
        m_large_top = offset;
        m_large.last = block->prev_phys;
        return;
    }

    block->size_flags = bytes | kFree | (block->size_flags & kPrevFree);
    BlockHeader* after = block_at(next);
    after->prev_phys = offset;
    after->size_flags |= kPrevFree;
    insert_free(offset);
}

// Trims a used block to `block_bytes`, freeing the tail when it can hold a block.
void Allocator::split(u32 offset, u32 block_bytes)
{
    BlockHeader* block = block_at(offset);
    const u32 bytes = block->size_flags & ~kFlagMask;

    if (bytes - block_bytes < kMinBlockBytes)
    {
        return;
    }

    const u32 rest = offset + block_bytes;
    const u32 rest_bytes = bytes - block_bytes;
    block->size_flags = block_bytes | (block->size_flags & kFlagMask);

    BlockHeader* tail = block_at(rest);
    tail->prev_phys = offset;
    tail->size_flags = rest_bytes;

    if (m_large.last == offset)
    {
        m_large.last = rest;
    }
    else
    {
        block_at(rest + rest_bytes)->prev_phys = rest;
    }

    release_block(rest);
}

void* Allocator::alloc_large(usize size, usize alignment)
{
    if (size > kMaxArenaBytes || alignment > kMaxArenaBytes) [[unlikely]]
    {
        return nullptr;
    }

    const u32 block_bytes = block_bytes_for(size);
    const u32 align = static_cast<u32>(alignment);
    const u32 search = align <= kGranule ? block_bytes : block_bytes + align + kMinBlockBytes;

    u32 offset = find_free(search);

    if (offset == kNoBlock)
    {
        offset = extend(search);

        if (offset == kNoBlock) [[unlikely]]
        {
            return nullptr;
        }
    }
    else
    {
#if EMBER_ENABLE_MEM_TRACKING
        check_poison(block_at(offset), block_size(offset));
#endif // EMBER_ENABLE_MEM_TRACKING
        mark_used(offset);
    }

    if (align > kGranule)
    {
        // Move the payload up to the alignment and free the block in front of it.
        const u32 payload = offset + kBlockHeaderBytes;
        const u32 misalign = static_cast<u32>((m_base + payload) & (align - 1));

        // A multiple of 16, so the front is always big enough to be a free block.
        const u32 front = misalign == 0 ? 0 : align - misalign;

        if (front != 0)
        {
            BlockHeader* block = block_at(offset);
            const u32 bytes = block->size_flags & ~kFlagMask;
            const u32 moved = offset + front;

            BlockHeader* aligned = block_at(moved);
            aligned->prev_phys = offset;
            aligned->size_flags = bytes - front;
            block->size_flags = front | (block->size_flags & kPrevFree);

            if (m_large.last == offset)
            {
                m_large.last = moved;
            }
            else
            {
                block_at(moved + bytes - front)->prev_phys = moved;
            }

            // The front block's neighbour below is used, so it only joins a bin.
#if EMBER_ENABLE_MEM_TRACKING
            fill(reinterpret_cast<u8*>(block) + kPoisonOffset, front - kPoisonOffset, kFreedPattern);
            block->magic = 0;
#endif // EMBER_ENABLE_MEM_TRACKING
            block->size_flags |= kFree;
            aligned->size_flags |= kPrevFree;
            insert_free(offset);
            offset = moved;
        }
    }

    split(offset, block_bytes);

    BlockHeader* block = block_at(offset);
    void* payload = reinterpret_cast<u8*>(block) + kBlockHeaderBytes;

#if EMBER_ENABLE_MEM_TRACKING
    block->magic = kBlockMagic;
    block->requested = static_cast<u32>(size);
    block->tag = 0;
    fill(payload, (block->size_flags & ~kFlagMask) - kBlockHeaderBytes, kFreshPattern);
#endif // EMBER_ENABLE_MEM_TRACKING

    return payload;
}

usize Allocator::free_large(void* pointer)
{
    BlockHeader* block = static_cast<BlockHeader*>(static_cast<void*>(static_cast<u8*>(pointer) - kBlockHeaderBytes));
    const u32 offset = static_cast<u32>(reinterpret_cast<usize>(block) - m_base);

#if EMBER_ENABLE_MEM_TRACKING
    if (!is_live_block(block)) [[unlikely]]
    {
        fault(Fault::DoubleFree, pointer, 0);
        return 0;
    }
#endif // EMBER_ENABLE_MEM_TRACKING

    const u32 bytes = block->size_flags & ~kFlagMask;
    release_block(offset);
    return bytes;
}

bool Allocator::resize_large_in_place(void* pointer, usize size)
{
    if (size > kMaxArenaBytes) [[unlikely]]
    {
        return false;
    }

    const u32 offset = static_cast<u32>(reinterpret_cast<usize>(pointer) - kBlockHeaderBytes - m_base);
    BlockHeader* block = block_at(offset);
    const u32 block_bytes = block_bytes_for(size);
    const u32 bytes = block->size_flags & ~kFlagMask;

    if (block_bytes <= bytes)
    {
        split(offset, block_bytes);
        return true;
    }

    const u32 next = offset + bytes;

    if (next >= m_large_top)
    {
        if (!grow_large(block_bytes - bytes))
        {
            return false;
        }

        block->size_flags = block_bytes | (block->size_flags & kFlagMask);
        return true;
    }

    if ((block_at(next)->size_flags & kFree) == 0 || bytes + block_size(next) < block_bytes)
    {
        return false;
    }

    const u32 merged = bytes + block_size(next);
    remove_free(next);
    block->size_flags = merged | (block->size_flags & kFlagMask);

    // A free block is never on top, so a block follows the merged one.
    BlockHeader* after = block_at(offset + merged);
    after->prev_phys = offset;
    after->size_flags &= ~kPrevFree;
    split(offset, block_bytes);
    return true;
}

usize Allocator::largest_free_block() const
{
    if (m_large.first_level_map == 0)
    {
        return 0;
    }

    const u32 first_level = highest_bit_index(m_large.first_level_map);
    const u32 second_level = highest_bit_index(m_large.second_level_map[first_level]);
    usize largest = 0;

    for (u32 offset = m_large.heads[first_level][second_level]; offset != kNoBlock;
         offset = links_of(block_at(offset))->next)
    {
        const usize bytes = block_size(offset);
        largest = bytes > largest ? bytes : largest;
    }

    return largest;
}

#if EMBER_ENABLE_MEM_TRACKING

bool Allocator::is_live_block(const BlockHeader* block) const
{
    const usize offset = reinterpret_cast<usize>(block) - m_base;

    return offset < m_large_top && block->magic == kBlockMagic && (block->size_flags & kFree) == 0 &&
           offset + (block->size_flags & ~kFlagMask) <= m_large_top;
}

// A binned block is poisoned past its links. Checks the first and last 256 bytes, which keeps
// loads quick and still catches a write through a stale pointer to a block's start or end.
void Allocator::check_poison(const BlockHeader* block, u32 bytes)
{
    const u32* const words =
        static_cast<const u32*>(static_cast<const void*>(reinterpret_cast<const u8*>(block) + kPoisonOffset));
    const u32 count = (bytes - kPoisonOffset) / 4;
    const u32 head = count < 64 ? count : 64;
    const u32 tail = count > head + 64 ? count - 64 : head;
    const void* const payload = reinterpret_cast<const u8*>(block) + kBlockHeaderBytes;
    constexpr u32 kFirstPayloadWord = (kPoisonOffset - kBlockHeaderBytes) / 4;

    for (u32 word = 0; word < head; ++word)
    {
        if (words[word] != kFreedPattern) [[unlikely]]
        {
            fault(Fault::WriteAfterFree, payload, word + kFirstPayloadWord);
            return;
        }
    }

    for (u32 word = tail; word < count; ++word)
    {
        if (words[word] != kFreedPattern) [[unlikely]]
        {
            fault(Fault::WriteAfterFree, payload, word + kFirstPayloadWord);
            return;
        }
    }
}

#endif // EMBER_ENABLE_MEM_TRACKING

} // namespace ember::mem
