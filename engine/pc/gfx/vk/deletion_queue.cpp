// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: deletion_queue.cpp
// Brief: Destroying the Vulkan objects a frame retired, once that frame has finished.
// ================================================================================================

#include "ember/engine/pc/gfx/vk/deletion_queue.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/pc/gfx/vk/device.hpp"

namespace ember::gfx::vk
{

DeletionQueue::~DeletionQueue()
{
    EMBER_ASSERT_MSG(m_items.empty(), "vk::DeletionQueue destroyed with %u objects never freed", m_items.size());
}

void DeletionQueue::push(const Retired& retired)
{
    EMBER_ASSERT_MSG(!m_items.full(), "deletion queue full (%u)", kCapacity);
    m_items.push_back(retired);
}

void DeletionQueue::flush(Device& device)
{
    const VkDevice handle = device.handle();

    for (const Retired& item : m_items)
    {
        vkDestroyPipeline(handle, item.pipeline, nullptr);
        vkDestroyPipelineLayout(handle, item.pipeline_layout, nullptr);
        vkDestroyDescriptorSetLayout(handle, item.set_layout, nullptr);
        vkDestroyImageView(handle, item.view, nullptr);

        if (item.buffer != VK_NULL_HANDLE)
        {
            vmaDestroyBuffer(device.allocator(), item.buffer, item.allocation);
        }
        else if (item.image != VK_NULL_HANDLE)
        {
            vmaDestroyImage(device.allocator(), item.image, item.allocation);
        }
    }

    m_items.clear();
}

} // namespace ember::gfx::vk
