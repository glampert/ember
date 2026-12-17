// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: frame.cpp
// Brief: Frames in flight: their command buffers, fences, pools and upload buffers.
// ================================================================================================

#include "ember/engine/pc/gfx/vk/frame.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/pc/gfx/vk/check.hpp"
#include "ember/engine/pc/gfx/vk/device.hpp"

namespace ember::gfx::vk
{
namespace
{

// A frame's descriptors: the present pass's, the sprites' (a set per change of images), and one
// a static mesh pass (three images and the draw's uniforms): renderer::kMaxStaticMeshDraws draws
// of three passes, and the 2D on top.
constexpr u32 kFrameDescriptorSets = 1024;
constexpr u32 kFrameCombinedSamplers = 3 * kFrameDescriptorSets;
constexpr u32 kFrameUniformBuffers = kFrameDescriptorSets;

} // namespace

// ---- FrameContext -----------------------------------------------------------------------------

FrameContext::~FrameContext()
{
    EMBER_ASSERT_MSG(m_command_pool == VK_NULL_HANDLE && m_fence == VK_NULL_HANDLE &&
                         m_image_available == VK_NULL_HANDLE && m_descriptors == VK_NULL_HANDLE,
                     "vk::FrameContext destroyed without shutdown()");
}

bool FrameContext::init(Device& device)
{
    const VkDevice handle = device.handle();

    VkCommandPoolCreateInfo pool = {};
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool.queueFamilyIndex = device.queue_family();
    if (!EMBER_VK_CHECK(vkCreateCommandPool(handle, &pool, nullptr, &m_command_pool)))
    {
        m_command_pool = VK_NULL_HANDLE;
        return false;
    }

    VkCommandBufferAllocateInfo allocate = {};
    allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate.commandPool = m_command_pool;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    if (!EMBER_VK_CHECK(vkAllocateCommandBuffers(handle, &allocate, &m_command_buffer)))
    {
        return false;
    }

    VkSemaphoreCreateInfo semaphore = {};
    semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    if (!EMBER_VK_CHECK(vkCreateSemaphore(handle, &semaphore, nullptr, &m_image_available)))
    {
        m_image_available = VK_NULL_HANDLE;
        return false;
    }

    // Signalled, so the first wait on the slot returns at once.
    VkFenceCreateInfo fence = {};
    fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (!EMBER_VK_CHECK(vkCreateFence(handle, &fence, nullptr, &m_fence)))
    {
        m_fence = VK_NULL_HANDLE;
        return false;
    }

    const VkDescriptorPoolSize sizes[] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kFrameCombinedSamplers },
                                           { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kFrameUniformBuffers } };
    VkDescriptorPoolCreateInfo descriptors = {};
    descriptors.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    descriptors.maxSets = kFrameDescriptorSets;
    descriptors.poolSizeCount = 2;
    descriptors.pPoolSizes = sizes;
    if (!EMBER_VK_CHECK(vkCreateDescriptorPool(handle, &descriptors, nullptr, &m_descriptors)))
    {
        m_descriptors = VK_NULL_HANDLE;
        return false;
    }

    if (!m_upload.create(device, kFrameUploadBytes,
                         VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                             VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                         MemoryUsage::Upload))
    {
        return false;
    }
    m_bump.reset(static_cast<usize>(kFrameUploadBytes));
    return true;
}

void FrameContext::shutdown(Device& device)
{
    const VkDevice handle = device.handle();

    m_deletions.flush(device);
    m_upload.destroy(device);
    vkDestroyDescriptorPool(handle, m_descriptors, nullptr);
    vkDestroyFence(handle, m_fence, nullptr);
    vkDestroySemaphore(handle, m_image_available, nullptr);
    vkDestroyCommandPool(handle, m_command_pool, nullptr);

    m_descriptors = VK_NULL_HANDLE;
    m_fence = VK_NULL_HANDLE;
    m_image_available = VK_NULL_HANDLE;
    m_command_pool = VK_NULL_HANDLE;
    m_command_buffer = VK_NULL_HANDLE;
}

UploadSpan FrameContext::allocate(VkDeviceSize bytes, VkDeviceSize alignment)
{
    usize offset = 0;
    if (!m_bump.allocate(static_cast<usize>(bytes), static_cast<usize>(alignment), &offset))
    {
        return {};
    }

    UploadSpan span;
    span.bytes = m_upload.bytes().subspan(offset, static_cast<usize>(bytes));
    span.buffer = m_upload.handle();
    span.offset = offset;
    return span;
}

VkDescriptorSet FrameContext::allocate_set(Device& device, VkDescriptorSetLayout layout)
{
    VkDescriptorSetAllocateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    info.descriptorPool = m_descriptors;
    info.descriptorSetCount = 1;
    info.pSetLayouts = &layout;

    VkDescriptorSet set = VK_NULL_HANDLE;
    const bool allocated = EMBER_VK_CHECK(vkAllocateDescriptorSets(device.handle(), &info, &set));
    EMBER_ASSERT_MSG(allocated, "frame descriptor pool exhausted (%u sets)", kFrameDescriptorSets);
    return allocated ? set : VK_NULL_HANDLE;
}

// ---- Frames -----------------------------------------------------------------------------------

bool Frames::init(Device& device)
{
    for (FrameContext& frame : m_frames)
    {
        if (!frame.init(device))
        {
            shutdown(device);
            return false;
        }
    }

    m_index = 0;
    m_last_submitted = kFramesInFlight;
    m_in_frame = false;
    return true;
}

void Frames::shutdown(Device& device)
{
    if (device.handle() == VK_NULL_HANDLE)
    {
        return;
    }

    device.wait_idle();
    for (FrameContext& frame : m_frames)
    {
        frame.shutdown(device);
    }
    m_in_frame = false;
}

FrameContext& Frames::begin(Device& device)
{
    EMBER_ASSERT_MSG(!m_in_frame, "frame begun twice");

    FrameContext& frame = m_frames[m_index];
    const VkDevice handle = device.handle();

    vkWaitForFences(handle, 1, &frame.m_fence, VK_TRUE, UINT64_MAX);
    vkResetFences(handle, 1, &frame.m_fence);

    frame.m_deletions.flush(device);
    frame.m_bump.reset();
    vkResetDescriptorPool(handle, frame.m_descriptors, 0);
    vkResetCommandPool(handle, frame.m_command_pool, 0);

    VkCommandBufferBeginInfo begin_info = {};
    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(frame.m_command_buffer, &begin_info);

    m_in_frame = true;
    return frame;
}

bool Frames::submit(Device& device, VkSemaphore wait, VkSemaphore signal)
{
    EMBER_ASSERT(m_in_frame);
    m_in_frame = false;

    FrameContext& frame = m_frames[m_index];

    // Upload memory may not be coherent: the frame's writes go out before the GPU reads them.
    if (frame.m_bump.used() > 0)
    {
        frame.m_upload.flush(device, 0, frame.m_bump.used());
    }

    const bool ended = EMBER_VK_CHECK(vkEndCommandBuffer(frame.m_command_buffer));

    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;

    VkSubmitInfo submit_info = {};
    submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit_info.waitSemaphoreCount = wait != VK_NULL_HANDLE ? 1u : 0u;
    submit_info.pWaitSemaphores = &wait;
    submit_info.pWaitDstStageMask = &wait_stage;
    submit_info.commandBufferCount = ended ? 1u : 0u;
    submit_info.pCommandBuffers = &frame.m_command_buffer;
    submit_info.signalSemaphoreCount = signal != VK_NULL_HANDLE ? 1u : 0u;
    submit_info.pSignalSemaphores = &signal;

    // Submitted even when recording failed, so the fence (and any semaphores) still signal.
    const bool submitted = EMBER_VK_CHECK(vkQueueSubmit(device.queue(), 1, &submit_info, frame.m_fence));

    m_last_submitted = m_index;
    m_index = (m_index + 1) % kFramesInFlight;
    return ended && submitted;
}

void Frames::wait_last_submit(Device& device)
{
    if (m_last_submitted < kFramesInFlight)
    {
        vkWaitForFences(device.handle(), 1, &m_frames[m_last_submitted].m_fence, VK_TRUE, UINT64_MAX);
    }
}

} // namespace ember::gfx::vk
