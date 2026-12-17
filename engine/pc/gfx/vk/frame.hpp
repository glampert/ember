// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: frame.hpp
// Brief: Frames in flight. Each FrameContext owns a command buffer, the fence its submission
//        signals, the semaphore its swapchain image is acquired with, a descriptor pool and an
//        upload buffer that its start resets, and a deletion queue that its start empties. Frames
//        cycles kFramesInFlight of them, so the CPU records one frame while the GPU runs the last.
// ================================================================================================
#pragma once

#include "ember/engine/pc/gfx/vk/buffer.hpp"
#include "ember/engine/pc/gfx/vk/bump_allocator.hpp"
#include "ember/engine/pc/gfx/vk/deletion_queue.hpp"
#include "ember/engine/pc/gfx/vk/vulkan.hpp"

#include <span>

namespace ember::gfx::vk
{

class Device;

constexpr u32 kFramesInFlight = 2;

// Per frame: canvas vertices, static mesh draws' uniforms and in-frame staging. Bigger uploads
// take the immediate path.
constexpr VkDeviceSize kFrameUploadBytes = 4 * 1024 * 1024;

// A piece of a frame's upload buffer: write `bytes`, then use `buffer` at `offset` in the frame.
struct UploadSpan
{
    std::span<u8> bytes;
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;

    bool valid() const { return buffer != VK_NULL_HANDLE; }
};

class FrameContext final
{
public:
    FrameContext() = default;
    FrameContext(const FrameContext&) = delete;
    FrameContext& operator=(const FrameContext&) = delete;
    ~FrameContext(); // asserts shutdown() ran

    bool init(Device& device);
    void shutdown(Device& device);

    VkCommandBuffer command_buffer() const { return m_command_buffer; }
    VkSemaphore image_available() const { return m_image_available; }
    DeletionQueue& deletions() { return m_deletions; }

    // Bytes in this frame's upload buffer, valid until the frame's slot comes round again. An
    // invalid span when the frame's budget (kFrameUploadBytes) is spent.
    UploadSpan allocate(VkDeviceSize bytes, VkDeviceSize alignment);

    // A descriptor set from this frame's pool, freed when the slot comes round again.
    VkDescriptorSet allocate_set(Device& device, VkDescriptorSetLayout layout);

private:
    friend class Frames;

    VkCommandPool m_command_pool = VK_NULL_HANDLE;
    VkCommandBuffer m_command_buffer = VK_NULL_HANDLE;
    VkFence m_fence = VK_NULL_HANDLE;
    VkSemaphore m_image_available = VK_NULL_HANDLE;
    VkDescriptorPool m_descriptors = VK_NULL_HANDLE;
    Buffer m_upload;
    BumpAllocator m_bump;
    DeletionQueue m_deletions;
};

class Frames final
{
public:
    Frames() = default;
    Frames(const Frames&) = delete;
    Frames& operator=(const Frames&) = delete;

    bool init(Device& device);
    void shutdown(Device& device);

    // Waits until the next slot's last submission has finished, empties its deletion queue,
    // resets its pools and begins its command buffer.
    FrameContext& begin(Device& device);

    // Ends the command buffer and submits it, signalling the slot's fence. `wait` (signalled by
    // an acquire, waited for at colour output) and `signal` (for the present) may be null.
    bool submit(Device& device, VkSemaphore wait, VkSemaphore signal);

    // Waits for the last submission to finish (a capture's copy).
    void wait_last_submit(Device& device);

    bool in_frame() const { return m_in_frame; }
    FrameContext& current() { return m_frames[m_index]; }

private:
    FrameContext m_frames[kFramesInFlight];
    u32 m_index = 0;
    u32 m_last_submitted = kFramesInFlight; // none yet
    bool m_in_frame = false;
};

} // namespace ember::gfx::vk
