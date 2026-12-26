// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: pipeline.cpp
// Brief: Graphics pipeline creation from a PipelineDesc.
// ================================================================================================

#include "ember/engine/pc/gfx/vk/pipeline.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/pc/gfx/vk/check.hpp"
#include "ember/engine/pc/gfx/vk/device.hpp"

namespace ember::gfx::vk
{
namespace
{

constexpr u32 kMaxAttributes = 8;
constexpr u32 kMaxBindings = 8;

VkShaderModule create_shader_module(VkDevice device, std::span<const u32> code)
{
    VkShaderModuleCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = code.size_bytes();
    info.pCode = code.data();

    VkShaderModule module = VK_NULL_HANDLE;
    return EMBER_VK_CHECK(vkCreateShaderModule(device, &info, nullptr, &module)) ? module : VK_NULL_HANDLE;
}

VkPipelineColorBlendAttachmentState blend_state(Blend blend)
{
    VkPipelineColorBlendAttachmentState state = {};
    state.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    if (blend == Blend::Opaque)
    {
        return state;
    }

    // The 2D blends write alpha through unchanged, as the GS does with no FBA: the destination's
    // alpha is the source's. The 3D passes over drawn pixels keep the target's alpha (nothing
    // reads it: the present pass and captures take RGB).
    state.blendEnable = VK_TRUE;
    state.colorBlendOp = VK_BLEND_OP_ADD;
    state.alphaBlendOp = VK_BLEND_OP_ADD;
    state.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    state.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;

    switch (blend)
    {
    case Blend::Opaque: break;
    case Blend::GsAlpha:
        state.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        state.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        break;
    case Blend::Additive:
        state.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        state.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        break;
    case Blend::MultiplyDest:
        // Cs * Cd + Cd * As, with Cs = As: Cd * 2As. The target's alpha is kept.
        state.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
        state.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        state.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        state.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        break;
    case Blend::Add:
        state.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        state.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        state.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        state.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        break;
    }
    state.alphaBlendOp = VK_BLEND_OP_ADD;
    return state;
}

} // namespace

Pipeline::~Pipeline()
{
    EMBER_ASSERT_MSG(m_pipeline == VK_NULL_HANDLE && m_layout == VK_NULL_HANDLE && m_set_layout == VK_NULL_HANDLE,
                     "vk::Pipeline destroyed without destroy() or retire()");
}

bool Pipeline::create(Device& device, const PipelineDesc& desc)
{
    EMBER_ASSERT(!valid());
    EMBER_VERIFY_MSG(desc.attributes.size() <= kMaxAttributes && desc.bindings.size() <= kMaxBindings,
                     "pipeline %s: too many attributes or bindings", desc.name);

    const VkDevice handle = device.handle();

    // Set 0 and the layout.
    if (!desc.bindings.empty())
    {
        VkDescriptorSetLayoutBinding bindings[kMaxBindings] = {};
        for (usize i = 0; i < desc.bindings.size(); ++i)
        {
            bindings[i].binding = desc.bindings[i].binding;
            bindings[i].descriptorType = desc.bindings[i].type;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = desc.bindings[i].stages;
        }

        VkDescriptorSetLayoutCreateInfo set = {};
        set.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        set.bindingCount = static_cast<u32>(desc.bindings.size());
        set.pBindings = bindings;
        if (!EMBER_VK_CHECK(vkCreateDescriptorSetLayout(handle, &set, nullptr, &m_set_layout)))
        {
            m_set_layout = VK_NULL_HANDLE;
            return false;
        }
    }

    VkPushConstantRange push_constants = {};
    push_constants.stageFlags = desc.push_constant_stages;
    push_constants.size = desc.push_constant_bytes;

    VkPipelineLayoutCreateInfo layout = {};
    layout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout.setLayoutCount = m_set_layout != VK_NULL_HANDLE ? 1u : 0u;
    layout.pSetLayouts = &m_set_layout;
    layout.pushConstantRangeCount = desc.push_constant_bytes > 0 ? 1u : 0u;
    layout.pPushConstantRanges = &push_constants;
    if (!EMBER_VK_CHECK(vkCreatePipelineLayout(handle, &layout, nullptr, &m_layout)))
    {
        m_layout = VK_NULL_HANDLE;
        destroy(device);
        return false;
    }

    // Shaders.
    const VkShaderModule vertex_shader = create_shader_module(handle, desc.vertex_shader);
    const VkShaderModule fragment_shader = create_shader_module(handle, desc.fragment_shader);

    VkPipelineShaderStageCreateInfo stages[2] = {};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex_shader;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment_shader;
    stages[1].pName = "main";

    // Fixed function.
    VkVertexInputBindingDescription binding = {};
    binding.binding = 0;
    binding.stride = desc.vertex_stride;
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    VkVertexInputAttributeDescription attributes[kMaxAttributes] = {};
    for (usize i = 0; i < desc.attributes.size(); ++i)
    {
        attributes[i].location = desc.attributes[i].location;
        attributes[i].binding = 0;
        attributes[i].format = desc.attributes[i].format;
        attributes[i].offset = desc.attributes[i].offset;
    }

    VkPipelineVertexInputStateCreateInfo vertex_input = {};
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertex_input.vertexBindingDescriptionCount = desc.vertex_stride > 0 ? 1u : 0u;
    vertex_input.pVertexBindingDescriptions = &binding;
    vertex_input.vertexAttributeDescriptionCount = static_cast<u32>(desc.attributes.size());
    vertex_input.pVertexAttributeDescriptions = attributes;

    VkPipelineInputAssemblyStateCreateInfo input_assembly = {};
    input_assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    input_assembly.topology = desc.topology;
    input_assembly.primitiveRestartEnable = desc.primitive_restart ? VK_TRUE : VK_FALSE;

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

    VkPipelineDepthStencilStateCreateInfo depth = {};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth.depthTestEnable = desc.depth_test ? VK_TRUE : VK_FALSE;
    depth.depthWriteEnable = desc.depth_write ? VK_TRUE : VK_FALSE;
    depth.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;

    const VkPipelineColorBlendAttachmentState blend_attachment = blend_state(desc.blend);
    VkPipelineColorBlendStateCreateInfo blend = {};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = 1;
    blend.pAttachments = &blend_attachment;

    const VkDynamicState dynamic_states[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dynamic = {};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;

    VkPipelineRenderingCreateInfoKHR rendering = {};
    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &desc.color_format;
    rendering.depthAttachmentFormat = desc.depth_format;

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
    info.pDepthStencilState = desc.depth_format != VK_FORMAT_UNDEFINED ? &depth : nullptr;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = m_layout;

    bool created = vertex_shader != VK_NULL_HANDLE && fragment_shader != VK_NULL_HANDLE;
    if (created)
    {
        const VkResult result = vkCreateGraphicsPipelines(handle, VK_NULL_HANDLE, 1, &info, nullptr, &m_pipeline);
        created = check(result, "vkCreateGraphicsPipelines");
    }

    vkDestroyShaderModule(handle, fragment_shader, nullptr);
    vkDestroyShaderModule(handle, vertex_shader, nullptr);

    if (!created)
    {
        log::error(log::Channel::Renderer, "Pipeline %s could not be created", desc.name);
        m_pipeline = VK_NULL_HANDLE;
        destroy(device);
        return false;
    }
    return true;
}

void Pipeline::destroy(Device& device)
{
    const VkDevice handle = device.handle();
    vkDestroyPipeline(handle, m_pipeline, nullptr);
    vkDestroyPipelineLayout(handle, m_layout, nullptr);
    vkDestroyDescriptorSetLayout(handle, m_set_layout, nullptr);

    m_pipeline = VK_NULL_HANDLE;
    m_layout = VK_NULL_HANDLE;
    m_set_layout = VK_NULL_HANDLE;
}

void Pipeline::retire(DeletionQueue& queue)
{
    if (m_pipeline != VK_NULL_HANDLE || m_layout != VK_NULL_HANDLE)
    {
        Retired retired;
        retired.pipeline = m_pipeline;
        retired.pipeline_layout = m_layout;
        retired.set_layout = m_set_layout;
        queue.push(retired);
    }

    m_pipeline = VK_NULL_HANDLE;
    m_layout = VK_NULL_HANDLE;
    m_set_layout = VK_NULL_HANDLE;
}

} // namespace ember::gfx::vk
