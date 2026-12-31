// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: upload.cpp
// Brief: Staged copies into images and buffers, in a frame or immediately.
// ================================================================================================

#include "ember/engine/pc/gfx/vk/upload.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/pc/gfx/vk/buffer.hpp"
#include "ember/engine/pc/gfx/vk/device.hpp"
#include "ember/engine/pc/gfx/vk/frame.hpp"

#include <cstring>

namespace ember::gfx::vk
{
namespace
{

constexpr VkDeviceSize kStagingAlignment = 16;

// Where staged bytes come from: the frame's upload buffer, or a staging buffer of their own.
struct Staging
{
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
};

constexpr u32 kMaxImageLevels = 16;

u32 level_extent(u32 extent, u32 level)
{
    return extent >> level != 0 ? extent >> level : 1u;
}

// The bytes of every level of `image`, level 0 first, each packed. Only an assert reads it, which
// builds without asserts compile but never call.
[[maybe_unused]] usize image_bytes(const Image& image)
{
    usize bytes = 0;
    for (u32 l = 0; l < image.levels(); ++l)
    {
        bytes += static_cast<usize>(level_extent(image.width(), l)) * level_extent(image.height(), l) *
                 format_texel_bytes(image.format());
    }
    return bytes;
}

void record_image_copy(VkCommandBuffer command_buffer, Image& image, Staging staging, ImageState after)
{
    EMBER_ASSERT(image.levels() <= kMaxImageLevels);
    image.transition(command_buffer, ImageState::TransferDst);

    // Each level packed after the one before.
    VkBufferImageCopy regions[kMaxImageLevels] = {};
    VkDeviceSize offset = staging.offset;
    for (u32 l = 0; l < image.levels(); ++l)
    {
        const u32 width = level_extent(image.width(), l);
        const u32 height = level_extent(image.height(), l);
        regions[l].bufferOffset = offset;
        regions[l].imageSubresource = { image.aspect(), l, 0, 1 };
        regions[l].imageExtent = { width, height, 1 };
        offset += static_cast<VkDeviceSize>(width) * height * format_texel_bytes(image.format());
    }
    vkCmdCopyBufferToImage(command_buffer, staging.buffer, image.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                           image.levels(), regions);

    image.transition(command_buffer, after);
}

void record_buffer_copy(VkCommandBuffer command_buffer, Buffer& buffer, VkDeviceSize offset, Staging staging,
                        VkDeviceSize bytes)
{
    VkBufferCopy region = {};
    region.srcOffset = staging.offset;
    region.dstOffset = offset;
    region.size = bytes;
    vkCmdCopyBuffer(command_buffer, staging.buffer, buffer.handle(), 1, &region);

    // The copy before anything that reads the buffer: vertex input, index fetch, shaders.
    VkMemoryBarrier barrier = {};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT |
                            VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 1, &barrier, 0, nullptr, 0, nullptr);
}

} // namespace

bool UploadQueue::upload_image(Image& image, std::span<const u8> texels, ImageState after)
{
    EMBER_ASSERT(m_device != nullptr && image.valid());
    EMBER_ASSERT_MSG(texels.size() == image_bytes(image), "image upload of %zu bytes for a %ux%u image of %u levels",
                     texels.size(), image.width(), image.height(), image.levels());

    // In the frame, when its budget allows.
    if (m_frame != nullptr)
    {
        const UploadSpan span = m_frame->allocate(texels.size(), kStagingAlignment);
        if (span.valid())
        {
            std::memcpy(span.bytes.data(), texels.data(), texels.size());
            record_image_copy(m_frame->command_buffer(), image, { span.buffer, span.offset }, after);
            return true;
        }
    }

    Buffer staging;
    if (!staging.create(*m_device, texels.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemoryUsage::Upload))
    {
        return false;
    }
    std::memcpy(staging.bytes().data(), texels.data(), texels.size());
    staging.flush(*m_device, 0, texels.size());

    // The immediate copy runs before the frame being recorded, if any, is submitted: the image
    // must not already be used in that frame, or its tracked state would be out of order.
    VkCommandBuffer command_buffer = m_device->begin_immediate();
    record_image_copy(command_buffer, image, { staging.handle(), 0 }, after);
    const bool done = m_device->end_immediate();

    staging.destroy(*m_device);
    return done;
}

bool UploadQueue::upload_buffer(Buffer& buffer, VkDeviceSize offset, std::span<const u8> bytes)
{
    EMBER_ASSERT(m_device != nullptr && buffer.valid() && offset + bytes.size() <= buffer.size());

    if (m_frame != nullptr)
    {
        const UploadSpan span = m_frame->allocate(bytes.size(), kStagingAlignment);
        if (span.valid())
        {
            std::memcpy(span.bytes.data(), bytes.data(), bytes.size());
            record_buffer_copy(m_frame->command_buffer(), buffer, offset, { span.buffer, span.offset }, bytes.size());
            return true;
        }
    }

    Buffer staging;
    if (!staging.create(*m_device, bytes.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemoryUsage::Upload))
    {
        return false;
    }
    std::memcpy(staging.bytes().data(), bytes.data(), bytes.size());
    staging.flush(*m_device, 0, bytes.size());

    VkCommandBuffer command_buffer = m_device->begin_immediate();
    record_buffer_copy(command_buffer, buffer, offset, { staging.handle(), 0 }, bytes.size());
    const bool done = m_device->end_immediate();

    staging.destroy(*m_device);
    return done;
}

} // namespace ember::gfx::vk
