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

void record_image_copy(VkCommandBuffer command_buffer, Image& image, Staging staging, ImageState after)
{
    image.transition(command_buffer, ImageState::TransferDst);

    VkBufferImageCopy region = {};
    region.bufferOffset = staging.offset;
    region.imageSubresource = { image.aspect(), 0, 0, 1 };
    region.imageExtent = { image.width(), image.height(), 1 };
    vkCmdCopyBufferToImage(command_buffer, staging.buffer, image.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                           &region);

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
    EMBER_ASSERT_MSG(texels.size() ==
                         static_cast<usize>(image.width()) * image.height() * format_texel_bytes(image.format()),
                     "image upload of %zu bytes for a %ux%u image", texels.size(), image.width(), image.height());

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
