// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: backend.cpp
// Brief: renderer::Backend on PC: Vulkan. Clears to the frame's colour with the dynamic-rendering
//        load op, then draws the canvas triangles with one pipeline from a per-frame host-visible
//        vertex buffer. Memory is allocated by hand until VMA arrives in milestone M3.
// ================================================================================================

#include "ember/engine/renderer/backend.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/pc/gfx/vk/context.hpp"

#include <cstddef>
#include <cstring>

namespace ember::renderer
{
namespace
{

namespace vk = gfx::vk;

constexpr u32 kCanvasVertexShader[] = {
#include "shaders/canvas.vert.spv.inc"
};

constexpr u32 kCanvasFragmentShader[] = {
#include "shaders/canvas.frag.spv.inc"
};

constexpr VkDeviceSize kVertexBufferBytes = kMaxCanvasVertices * sizeof(CanvasVertex);

struct PushConstants
{
    f32 pixel_to_ndc[2];
};

struct VertexBuffer
{
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
};

struct State
{
    vk::Context context;
    VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VertexBuffer vertex_buffers[vk::kFramesInFlight];
    u16 width = 0;
    u16 height = 0;
};

static State s_state;

VkShaderModule create_shader_module(VkDevice device, const u32* code, usize bytes)
{
    VkShaderModuleCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = bytes;
    info.pCode = code;

    VkShaderModule module = VK_NULL_HANDLE;
    vkCreateShaderModule(device, &info, nullptr, &module);
    return module;
}

bool create_pipeline()
{
    VkDevice device = s_state.context.device();

    VkPushConstantRange push_constants = {};
    push_constants.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    push_constants.size = sizeof(PushConstants);

    VkPipelineLayoutCreateInfo layout = {};
    layout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &push_constants;
    if (vkCreatePipelineLayout(device, &layout, nullptr, &s_state.pipeline_layout) != VK_SUCCESS)
    {
        return false;
    }

    const VkShaderModule vertex_shader = create_shader_module(device, kCanvasVertexShader, sizeof(kCanvasVertexShader));
    const VkShaderModule fragment_shader =
        create_shader_module(device, kCanvasFragmentShader, sizeof(kCanvasFragmentShader));

    VkPipelineShaderStageCreateInfo stages[2] = {};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex_shader;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment_shader;
    stages[1].pName = "main";

    // CanvasVertex: f32 x, y, then RGBA8 with alpha already in UNORM scale (kColorAlphaOpaque).
    VkVertexInputBindingDescription binding = {};
    binding.binding = 0;
    binding.stride = sizeof(CanvasVertex);
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    VkVertexInputAttributeDescription attributes[2] = {};
    attributes[0].location = 0;
    attributes[0].format = VK_FORMAT_R32G32_SFLOAT;
    attributes[0].offset = offsetof(CanvasVertex, position);
    attributes[1].location = 1;
    attributes[1].format = VK_FORMAT_R8G8B8A8_UNORM;
    attributes[1].offset = offsetof(CanvasVertex, color);

    VkPipelineVertexInputStateCreateInfo vertex_input = {};
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertex_input.vertexBindingDescriptionCount = 1;
    vertex_input.pVertexBindingDescriptions = &binding;
    vertex_input.vertexAttributeDescriptionCount = 2;
    vertex_input.pVertexAttributeDescriptions = attributes;

    VkPipelineInputAssemblyStateCreateInfo input_assembly = {};
    input_assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewport = {};
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterization = {};
    rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.cullMode = VK_CULL_MODE_NONE; // The GS has no culling either.
    rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterization.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample = {};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // The GS's (Cs - Cd) * As + Cd.
    VkPipelineColorBlendAttachmentState blend_attachment = {};
    blend_attachment.blendEnable = VK_TRUE;
    blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend_attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_attachment.colorBlendOp = VK_BLEND_OP_ADD;
    blend_attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend_attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    blend_attachment.alphaBlendOp = VK_BLEND_OP_ADD;
    blend_attachment.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    VkPipelineColorBlendStateCreateInfo blend = {};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = 1;
    blend.pAttachments = &blend_attachment;

    const VkDynamicState dynamic_states[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };

    VkPipelineDynamicStateCreateInfo dynamic = {};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;

    // TODO(M3): take the colour and depth formats from renderer::Config (no depth buffer yet).
    const VkFormat color_format = s_state.context.color_format();

    VkPipelineRenderingCreateInfoKHR rendering = {};
    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &color_format;

    VkGraphicsPipelineCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.pNext = &rendering;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertex_input;
    info.pInputAssemblyState = &input_assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &rasterization;
    info.pMultisampleState = &multisample;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = s_state.pipeline_layout;

    const VkResult result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &s_state.pipeline);

    vkDestroyShaderModule(device, fragment_shader, nullptr);
    vkDestroyShaderModule(device, vertex_shader, nullptr);

    if (result != VK_SUCCESS)
    {
        log::error(log::Channel::Renderer, "vkCreateGraphicsPipelines failed: %d", static_cast<int>(result));
        return false;
    }
    return true;
}

bool create_vertex_buffer(VertexBuffer* out)
{
    VkDevice device = s_state.context.device();

    VkBufferCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = kVertexBufferBytes;
    info.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device, &info, nullptr, &out->buffer) != VK_SUCCESS)
    {
        return false;
    }

    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(device, out->buffer, &requirements);

    VkMemoryAllocateInfo allocate = {};
    allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate.allocationSize = requirements.size;
    if (!s_state.context.find_memory_type(requirements.memoryTypeBits,
                                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                          &allocate.memoryTypeIndex))
    {
        log::error(log::Channel::Renderer, "No host-visible coherent memory for the vertex buffer");
        return false;
    }

    if (vkAllocateMemory(device, &allocate, nullptr, &out->memory) != VK_SUCCESS)
    {
        return false;
    }

    vkBindBufferMemory(device, out->buffer, out->memory, 0);
    return vkMapMemory(device, out->memory, 0, VK_WHOLE_SIZE, 0, &out->mapped) == VK_SUCCESS;
}

void destroy_vertex_buffer(VertexBuffer* buffer)
{
    VkDevice device = s_state.context.device();

    if (buffer->memory != VK_NULL_HANDLE)
    {
        vkUnmapMemory(device, buffer->memory);
        vkFreeMemory(device, buffer->memory, nullptr);
    }
    vkDestroyBuffer(device, buffer->buffer, nullptr);

    *buffer = VertexBuffer{};
}

f32 to_unorm(u8 value)
{
    return static_cast<f32>(value) / 255.0f;
}

} // namespace

bool Backend::init(const Config& config, sys::Window& window)
{
    EMBER_VERIFY_MSG(!m_initialized, "renderer backend initialized twice");

    s_state.width = config.width;
    s_state.height = config.height;
    m_width = config.width;
    m_height = config.height;

    if (!s_state.context.init(window, EMBER_BUILD_DEBUG != 0))
    {
        s_state.context.shutdown();
        return false;
    }

    bool ok = create_pipeline();
    for (u32 i = 0; ok && i < vk::kFramesInFlight; ++i)
    {
        ok = create_vertex_buffer(&s_state.vertex_buffers[i]);
    }

    m_initialized = true; // So shutdown() releases whatever was created.
    if (!ok)
    {
        shutdown();
        return false;
    }

    return true;
}

void Backend::shutdown()
{
    if (!m_initialized)
    {
        return;
    }

    VkDevice device = s_state.context.device();
    if (device != VK_NULL_HANDLE)
    {
        vkDeviceWaitIdle(device);

        for (VertexBuffer& buffer : s_state.vertex_buffers)
        {
            destroy_vertex_buffer(&buffer);
        }

        vkDestroyPipeline(device, s_state.pipeline, nullptr);
        vkDestroyPipelineLayout(device, s_state.pipeline_layout, nullptr);
        s_state.pipeline = VK_NULL_HANDLE;
        s_state.pipeline_layout = VK_NULL_HANDLE;
    }

    s_state.context.shutdown();
    m_initialized = false;
}

bool Backend::set_display(const DisplayConfig& /*display*/)
{
    // The window keeps its size: the PC has no display modes to switch.
    EMBER_ASSERT(m_initialized);
    return true;
}

void Backend::begin_frame()
{
    EMBER_ASSERT(m_initialized);
}

bool Backend::capture_displayed(Image& /*out*/)
{
    // The swapchain image belongs to the presentation engine between frames.
    return false;
}

void Backend::submit(const FrameData& frame, Image* capture)
{
    EMBER_ASSERT(m_initialized);
    EMBER_ASSERT(frame.vertex_count <= kMaxCanvasVertices && frame.vertex_count % 3 == 0);

    vk::FrameTarget target;
    if (!s_state.context.begin_frame(&target))
    {
        return; // The swapchain was recreated; this frame is dropped.
    }

    VertexBuffer& vertices = s_state.vertex_buffers[target.frame_index];
    if (frame.vertex_count > 0)
    {
        std::memcpy(vertices.mapped, frame.vertices, frame.vertex_count * sizeof(CanvasVertex));
    }

    VkRenderingAttachmentInfoKHR color = {};
    color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR;
    color.imageView = target.view;
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color.float32[0] = to_unorm(frame.clear_color.r);
    color.clearValue.color.float32[1] = to_unorm(frame.clear_color.g);
    color.clearValue.color.float32[2] = to_unorm(frame.clear_color.b);
    color.clearValue.color.float32[3] = 1.0f;

    VkRenderingInfoKHR rendering = {};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO_KHR;
    rendering.renderArea.extent = target.extent;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;

    VkCommandBuffer command_buffer = target.command_buffer;
    vkCmdBeginRenderingKHR(command_buffer, &rendering);

    if (frame.vertex_count > 0)
    {
        // The canvas fills the surface, whatever its pixel size (a high-DPI surface is larger
        // than the canvas); positions stay in canvas pixels.
        VkViewport viewport = {};
        viewport.width = static_cast<f32>(target.extent.width);
        viewport.height = static_cast<f32>(target.extent.height);
        viewport.maxDepth = 1.0f;

        VkRect2D scissor = {};
        scissor.extent = target.extent;

        PushConstants constants;
        constants.pixel_to_ndc[0] = 2.0f / static_cast<f32>(s_state.width);
        constants.pixel_to_ndc[1] = 2.0f / static_cast<f32>(s_state.height);

        const VkDeviceSize offset = 0;

        vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s_state.pipeline);
        vkCmdSetViewport(command_buffer, 0, 1, &viewport);
        vkCmdSetScissor(command_buffer, 0, 1, &scissor);
        vkCmdPushConstants(command_buffer, s_state.pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(constants),
                           &constants);
        vkCmdBindVertexBuffers(command_buffer, 0, 1, &vertices.buffer, &offset);
        vkCmdDraw(command_buffer, frame.vertex_count, 1, 0, 0);
    }

    vkCmdEndRenderingKHR(command_buffer);
    s_state.context.end_frame(capture != nullptr);

    if (capture != nullptr)
    {
        const VkExtent2D extent = s_state.context.capture_extent();
        capture->allocate(extent.width, extent.height);
        if (!capture->valid() || !s_state.context.read_capture(capture->pixels()))
        {
            capture->reset();
        }
    }
}

} // namespace ember::renderer
