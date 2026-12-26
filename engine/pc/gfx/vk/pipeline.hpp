// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: pipeline.hpp
// Brief: Graphics pipelines from a plain description: SPIR-V, vertex layout, the GS blend modes,
//        depth, attachment formats (dynamic rendering: no render pass objects), push constants and
//        one descriptor set. Viewport and scissor are dynamic.
// ================================================================================================
#pragma once

#include "ember/engine/pc/gfx/vk/deletion_queue.hpp"
#include "ember/engine/pc/gfx/vk/vulkan.hpp"
#include "ember/engine/types.hpp"

#include <span>

namespace ember::gfx::vk
{

class Device;

enum class Blend : u8
{
    Opaque,
    GsAlpha,      // the GS's (Cs - Cd) * As + Cd: classic alpha blending
    Additive,     // Cs * As + Cd
    MultiplyDest, // Cs * Cd + Cd * As: the GS's Cd * As with As up to 2.0, the shader writing
                  // Cs = As = As_gs / 256 (D-63)
    Add,          // Cs + Cd: the GS's Cs * FIX + Cd, the shader scaling Cs by FIX
};

struct VertexAttribute
{
    u32 location = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    u32 offset = 0;
};

struct DescriptorBinding
{
    u32 binding = 0;
    VkDescriptorType type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    VkShaderStageFlags stages = VK_SHADER_STAGE_FRAGMENT_BIT;
};

struct PipelineDesc
{
    const char* name = "pipeline"; // for logs

    std::span<const u32> vertex_shader;
    std::span<const u32> fragment_shader;

    // One interleaved vertex buffer, or none (stride 0: the shader makes its own vertices).
    u32 vertex_stride = 0;
    std::span<const VertexAttribute> attributes;
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    bool primitive_restart = false; // a strip topology's indexed draws restart at the all-ones index

    Blend blend = Blend::Opaque;

    // Depth compares GREATER_OR_EQUAL against a buffer cleared to 0 (far), as the GS's GEQUAL does.
    bool depth_test = false;
    bool depth_write = false;

    VkFormat color_format = VK_FORMAT_UNDEFINED;
    VkFormat depth_format = VK_FORMAT_UNDEFINED; // UNDEFINED: rendering has no depth attachment

    u32 push_constant_bytes = 0;
    VkShaderStageFlags push_constant_stages = VK_SHADER_STAGE_VERTEX_BIT;

    std::span<const DescriptorBinding> bindings; // set 0; empty for none
};

class Pipeline final
{
public:
    Pipeline() = default;
    Pipeline(const Pipeline&) = delete;
    Pipeline& operator=(const Pipeline&) = delete;
    ~Pipeline(); // asserts destroy() or retire() ran

    bool create(Device& device, const PipelineDesc& desc);
    void destroy(Device& device);

    // Hands the pipeline, its layout and set layout to a frame's deletion queue.
    void retire(DeletionQueue& queue);

    bool valid() const { return m_pipeline != VK_NULL_HANDLE; }
    VkPipeline handle() const { return m_pipeline; }
    VkPipelineLayout layout() const { return m_layout; }
    VkDescriptorSetLayout set_layout() const { return m_set_layout; }

private:
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkPipelineLayout m_layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_set_layout = VK_NULL_HANDLE;
};

} // namespace ember::gfx::vk
