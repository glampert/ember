// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: deletion_queue.hpp
// Brief: Vulkan objects retired while a frame may still use them: each frame in flight keeps a
//        queue, and destroys its contents once that frame's fence has signalled again, by which
//        time every earlier submission has finished too.
// ================================================================================================
#pragma once

#include "ember/engine/containers/array.hpp"
#include "ember/engine/pc/gfx/vk/vulkan.hpp"

namespace ember::gfx::vk
{

class Device;

// One retired object. Unused handles stay null; destroy() frees whatever is set.
struct Retired
{
    VkBuffer buffer = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VmaAllocation allocation = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
};

class DeletionQueue final
{
public:
    DeletionQueue() = default;
    DeletionQueue(const DeletionQueue&) = delete;
    DeletionQueue& operator=(const DeletionQueue&) = delete;
    ~DeletionQueue(); // asserts flush() emptied it

    // Fixed capacity: a frame retires a handful of objects (a resized render target, pipelines).
    static constexpr u32 kCapacity = 32;

    void push(const Retired& retired);

    // Destroys everything queued.
    void flush(Device& device);

    bool empty() const { return m_items.empty(); }

private:
    FixedArray<Retired, kCapacity> m_items;
};

} // namespace ember::gfx::vk
