// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: image.hpp
// Brief: A 2D Vulkan image with its view and VulkanMemoryAllocator memory, and the layout
//        transitions between the few states the backend uses, all from one table.
// ================================================================================================
#pragma once

#include "ember/engine/pc/gfx/vk/deletion_queue.hpp"
#include "ember/engine/pc/gfx/vk/vulkan.hpp"
#include "ember/engine/types.hpp"

namespace ember::gfx::vk
{

class Buffer;
class Device;

enum class ImageState : u8
{
    Undefined, // contents discarded
    TransferDst,
    TransferSrc,
    ColorAttachment,
    DepthAttachment,
    ShaderRead, // sampled by fragment shaders
    Present,    // handed to the presentation engine
    Count,
};

struct ImageStateInfo
{
    VkImageLayout layout;
    VkAccessFlags access;        // what the state writes or reads
    VkPipelineStageFlags stages; // where it does so
};

// The layout, access and stages of each state.
//
// Undefined names COLOR_ATTACHMENT_OUTPUT as its stage: a swapchain image leaves Undefined after
// the acquire semaphore, which the submit waits for at that stage, so the transition must not run
// earlier. For a new image the stage is merely earlier than needed.
constexpr ImageStateInfo image_state_info(ImageState state)
{
    switch (state)
    {
    case ImageState::Undefined: return { VK_IMAGE_LAYOUT_UNDEFINED, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT };
    case ImageState::TransferDst:
        return { VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT };
    case ImageState::TransferSrc:
        return { VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT };
    case ImageState::ColorAttachment:
        return { VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                 VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT };
    case ImageState::DepthAttachment:
        return { VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                 VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                 VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT };
    case ImageState::ShaderRead:
        return { VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_SHADER_READ_BIT,
                 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT };
    case ImageState::Present: return { VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, 0, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT };
    case ImageState::Count: break;
    }
    return { VK_IMAGE_LAYOUT_UNDEFINED, 0, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT };
}

// Records a barrier moving `image` (every mip level) from one state to the other. Moving to the same state still
// records one, ordering one frame's writes before the next frame's (an attachment reused).
void transition(VkCommandBuffer command_buffer, VkImage image, VkImageAspectFlags aspect, ImageState from,
                ImageState to);

// Bytes per texel of the formats the backend uploads or reads (0 for any other).
u32 format_texel_bytes(VkFormat format);
bool is_depth_format(VkFormat format);

struct ImageDesc
{
    u32 width = 0;
    u32 height = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageUsageFlags usage = 0;
    u32 levels = 1; // mip levels; the view covers them all
};

class Image final
{
public:
    Image() = default;
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;
    ~Image(); // asserts destroy() or retire() ran

    bool create(Device& device, const ImageDesc& desc);
    void destroy(Device& device);

    // Hands the image to a frame's deletion queue and forgets it.
    void retire(DeletionQueue& queue);

    // Records the barrier to `to` and remembers the new state.
    void transition(VkCommandBuffer command_buffer, ImageState to);

    bool valid() const { return m_image != VK_NULL_HANDLE; }
    VkImage handle() const { return m_image; }
    VkImageView view() const { return m_view; }
    VkFormat format() const { return m_format; }
    VkImageAspectFlags aspect() const;
    u32 width() const { return m_width; }
    u32 height() const { return m_height; }
    u32 levels() const { return m_levels; }
    ImageState state() const { return m_state; }

private:
    void forget(); // nulls every handle, freeing nothing

    VkImage m_image = VK_NULL_HANDLE;
    VkImageView m_view = VK_NULL_HANDLE;
    VmaAllocation m_allocation = VK_NULL_HANDLE;
    VkFormat m_format = VK_FORMAT_UNDEFINED;
    u32 m_width = 0;
    u32 m_height = 0;
    u32 m_levels = 1;
    ImageState m_state = ImageState::Undefined;
};

// Records a copy of the whole image into `buffer` (rows packed, no padding), leaving the image in
// TransferSrc. The buffer must hold width * height * format_texel_bytes bytes.
void record_image_to_buffer(VkCommandBuffer command_buffer, Image& image, const Buffer& buffer);

} // namespace ember::gfx::vk
