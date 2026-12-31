// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: image.cpp
// Brief: Images through VulkanMemoryAllocator, layout transitions and image-to-buffer copies.
// ================================================================================================

#include "ember/engine/pc/gfx/vk/image.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/pc/gfx/vk/buffer.hpp"
#include "ember/engine/pc/gfx/vk/check.hpp"
#include "ember/engine/pc/gfx/vk/device.hpp"

namespace ember::gfx::vk
{

void transition(VkCommandBuffer command_buffer, VkImage image, VkImageAspectFlags aspect, ImageState from,
                ImageState to)
{
    const ImageStateInfo src = image_state_info(from);
    const ImageStateInfo dst = image_state_info(to);

    VkImageMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = src.access;
    barrier.dstAccessMask = dst.access;
    barrier.oldLayout = src.layout;
    barrier.newLayout = dst.layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = { aspect, 0, VK_REMAINING_MIP_LEVELS, 0, 1 };

    vkCmdPipelineBarrier(command_buffer, src.stages, dst.stages, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

u32 format_texel_bytes(VkFormat format)
{
    switch (format)
    {
    case VK_FORMAT_R8_UINT:
    case VK_FORMAT_R8_UNORM: return 1;
    case VK_FORMAT_D16_UNORM: return 2;
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_D32_SFLOAT: return 4;
    default: return 0;
    }
}

bool is_depth_format(VkFormat format)
{
    return format == VK_FORMAT_D16_UNORM || format == VK_FORMAT_D32_SFLOAT || format == VK_FORMAT_X8_D24_UNORM_PACK32;
}

// ---- Image ------------------------------------------------------------------------------------

Image::~Image()
{
    EMBER_ASSERT_MSG(m_image == VK_NULL_HANDLE && m_view == VK_NULL_HANDLE,
                     "vk::Image destroyed without destroy() or retire()");
}

bool Image::create(Device& device, const ImageDesc& desc)
{
    EMBER_ASSERT(!valid() && desc.width > 0 && desc.height > 0 && desc.levels > 0);

    VkImageCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = desc.format;
    info.extent = { desc.width, desc.height, 1 };
    info.mipLevels = desc.levels;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = desc.usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo allocation = {};
    allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

    if (!EMBER_VK_CHECK(vmaCreateImage(device.allocator(), &info, &allocation, &m_image, &m_allocation, nullptr)))
    {
        m_image = VK_NULL_HANDLE;
        m_allocation = VK_NULL_HANDLE;
        return false;
    }

    m_format = desc.format;
    m_width = desc.width;
    m_height = desc.height;
    m_levels = desc.levels;
    m_state = ImageState::Undefined;

    VkImageViewCreateInfo view = {};
    view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view.image = m_image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = desc.format;
    view.subresourceRange = { aspect(), 0, desc.levels, 0, 1 };
    if (!EMBER_VK_CHECK(vkCreateImageView(device.handle(), &view, nullptr, &m_view)))
    {
        m_view = VK_NULL_HANDLE;
        destroy(device);
        return false;
    }

    return true;
}

void Image::destroy(Device& device)
{
    vkDestroyImageView(device.handle(), m_view, nullptr);
    if (m_image != VK_NULL_HANDLE)
    {
        vmaDestroyImage(device.allocator(), m_image, m_allocation);
    }

    forget();
}

void Image::retire(DeletionQueue& queue)
{
    if (m_image != VK_NULL_HANDLE)
    {
        Retired retired;
        retired.image = m_image;
        retired.view = m_view;
        retired.allocation = m_allocation;
        queue.push(retired);
    }

    forget();
}

void Image::transition(VkCommandBuffer command_buffer, ImageState to)
{
    EMBER_ASSERT(valid());
    vk::transition(command_buffer, m_image, aspect(), m_state, to);
    m_state = to;
}

void Image::forget()
{
    m_image = VK_NULL_HANDLE;
    m_view = VK_NULL_HANDLE;
    m_allocation = VK_NULL_HANDLE;
    m_format = VK_FORMAT_UNDEFINED;
    m_width = 0;
    m_height = 0;
    m_levels = 1;
    m_state = ImageState::Undefined;
}

VkImageAspectFlags Image::aspect() const
{
    return is_depth_format(m_format) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
}

void record_image_to_buffer(VkCommandBuffer command_buffer, Image& image, const Buffer& buffer)
{
    EMBER_ASSERT(buffer.size() >=
                 static_cast<VkDeviceSize>(image.width()) * image.height() * format_texel_bytes(image.format()));

    image.transition(command_buffer, ImageState::TransferSrc);

    VkBufferImageCopy region = {};
    region.imageSubresource = { image.aspect(), 0, 0, 1 };
    region.imageExtent = { image.width(), image.height(), 1 };
    vkCmdCopyImageToBuffer(command_buffer, image.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer.handle(), 1,
                           &region);

    // The copy's writes, made visible to the CPU once the submission's fence has signalled.
    VkBufferMemoryBarrier to_host = {};
    to_host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    to_host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    to_host.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_host.buffer = buffer.handle();
    to_host.size = VK_WHOLE_SIZE;
    vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1,
                         &to_host, 0, nullptr);
}

} // namespace ember::gfx::vk
