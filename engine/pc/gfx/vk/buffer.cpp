// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: buffer.cpp
// Brief: Buffers through VulkanMemoryAllocator, and the deletion queue.
// ================================================================================================

#include "ember/engine/pc/gfx/vk/buffer.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/pc/gfx/vk/check.hpp"
#include "ember/engine/pc/gfx/vk/device.hpp"

namespace ember::gfx::vk
{

// ---- DeletionQueue ----------------------------------------------------------------------------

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

// ---- Buffer -----------------------------------------------------------------------------------

Buffer::~Buffer()
{
    EMBER_ASSERT_MSG(m_buffer == VK_NULL_HANDLE, "vk::Buffer destroyed without destroy() or retire()");
}

bool Buffer::create(Device& device, VkDeviceSize size, VkBufferUsageFlags usage, MemoryUsage memory)
{
    EMBER_ASSERT(!valid() && size > 0);

    VkBufferCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo allocation = {};
    allocation.usage = VMA_MEMORY_USAGE_AUTO;
    switch (memory)
    {
    case MemoryUsage::Gpu: allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE; break;
    case MemoryUsage::Upload:
        allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        break;
    case MemoryUsage::Readback:
        allocation.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        break;
    }

    VmaAllocationInfo allocated = {};
    if (!check(vmaCreateBuffer(device.allocator(), &info, &allocation, &m_buffer, &m_allocation, &allocated),
               "vmaCreateBuffer"))
    {
        m_buffer = VK_NULL_HANDLE;
        m_allocation = VK_NULL_HANDLE;
        return false;
    }

    m_mapped = allocated.pMappedData;
    m_size = size;
    return true;
}

void Buffer::destroy(Device& device)
{
    if (m_buffer != VK_NULL_HANDLE)
    {
        vmaDestroyBuffer(device.allocator(), m_buffer, m_allocation);
    }

    m_buffer = VK_NULL_HANDLE;
    m_allocation = VK_NULL_HANDLE;
    m_mapped = nullptr;
    m_size = 0;
}

void Buffer::retire(DeletionQueue& queue)
{
    if (m_buffer != VK_NULL_HANDLE)
    {
        Retired retired;
        retired.buffer = m_buffer;
        retired.allocation = m_allocation;
        queue.push(retired);
    }

    m_buffer = VK_NULL_HANDLE;
    m_allocation = VK_NULL_HANDLE;
    m_mapped = nullptr;
    m_size = 0;
}

void Buffer::flush(Device& device, VkDeviceSize offset, VkDeviceSize size)
{
    EMBER_ASSERT(valid());
    vmaFlushAllocation(device.allocator(), m_allocation, offset, size);
}

void Buffer::invalidate(Device& device, VkDeviceSize offset, VkDeviceSize size)
{
    EMBER_ASSERT(valid());
    vmaInvalidateAllocation(device.allocator(), m_allocation, offset, size);
}

} // namespace ember::gfx::vk
