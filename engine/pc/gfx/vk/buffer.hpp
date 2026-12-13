// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: buffer.hpp
// Brief: A Vulkan buffer and its VulkanMemoryAllocator memory. Upload and Readback buffers stay
//        mapped for their whole life.
// ================================================================================================
#pragma once

#include "ember/engine/pc/gfx/vk/deletion_queue.hpp"
#include "ember/engine/pc/gfx/vk/vulkan.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::gfx::vk
{

class Device;

enum class MemoryUsage : u8
{
    Gpu,      // device-local, written by transfers
    Upload,   // host-visible, written in order by the CPU: vertices, staging
    Readback, // host-visible and cached, read by the CPU: captures
};

class Buffer final
{
public:
    Buffer() = default;
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer(); // asserts destroy() or retire() ran

    bool create(Device& device, VkDeviceSize size, VkBufferUsageFlags usage, MemoryUsage memory);
    void destroy(Device& device);

    // Hands the buffer to a frame's deletion queue and forgets it.
    void retire(DeletionQueue& queue);

    // Makes CPU writes visible to the GPU (Upload), or GPU writes visible to the CPU (Readback).
    // Free on coherent memory.
    void flush(Device& device, VkDeviceSize offset, VkDeviceSize size);
    void invalidate(Device& device, VkDeviceSize offset, VkDeviceSize size);

    bool valid() const { return m_buffer != VK_NULL_HANDLE; }
    VkBuffer handle() const { return m_buffer; }
    VkDeviceSize size() const { return m_size; }

    // The mapped bytes (Upload and Readback only).
    std::span<u8> bytes() const { return { static_cast<u8*>(m_mapped), m_mapped != nullptr ? m_size : 0 }; }

private:
    VkBuffer m_buffer = VK_NULL_HANDLE;
    VmaAllocation m_allocation = VK_NULL_HANDLE;
    void* m_mapped = nullptr;
    VkDeviceSize m_size = 0;
};

} // namespace ember::gfx::vk
