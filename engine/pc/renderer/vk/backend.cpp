// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: backend.cpp
// Brief: renderer::Backend on PC: Vulkan (D-45), on the gfx::vk layer (rendering.md §1.8).
//
// Each frame draws into the backend's own target, a colour and a depth image at the drawing size
// (D-57: the PS2 canvas by default, or the window's pixels, or a fixed size), then a present pass
// scales it into the window: nearest filter, aspect kept, black bars around it. Captures copy
// the target, so they are the drawing size whatever the window's.
//
//   frame start ── changed palettes ── canvas (or the splash) into the target ── [capture copy]
//               ── acquire ── present pass: target into the fitted rectangle ── submit, present
//
// The canvas draws in its order: triangle runs through the canvas pipeline, sprites (and the
// splash) through the sprite pipeline, which draws as the GS does: texels fetched and addressed
// in the shader, an indexed texture looked up in its palette before it is filtered, texels and
// palettes in the GS scale (D-61). Textures are resident for their whole life; palettes are 256 x 1
// images rewritten at the start of a frame that follows their update.
//
// Without a window (a sys::Window never initialized) the backend is headless: it draws and
// captures, and presents nothing. The unit tests run it that way.
// ================================================================================================

#include "ember/engine/renderer/backend.hpp"
#include "ember/engine/pc/renderer/vk/backend.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/assets/decode/gs_swizzle.hpp"
#include "ember/engine/containers/array.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/math/matrix.hpp"
#include "ember/engine/mem/mem.hpp"
#include "ember/engine/pc/gfx/vk/buffer.hpp"
#include "ember/engine/pc/gfx/vk/deletion_queue.hpp"
#include "ember/engine/pc/gfx/vk/device.hpp"
#include "ember/engine/pc/gfx/vk/fit.hpp"
#include "ember/engine/pc/gfx/vk/frame.hpp"
#include "ember/engine/pc/gfx/vk/image.hpp"
#include "ember/engine/pc/gfx/vk/pipeline.hpp"
#include "ember/engine/pc/gfx/vk/pixels.hpp"
#include "ember/engine/pc/gfx/vk/swapchain.hpp"
#include "ember/engine/pc/gfx/vk/upload.hpp"
#include "ember/engine/renderer/displacement.hpp"
#include "ember/engine/renderer/display.hpp"
#include "ember/engine/renderer/lighting.hpp"
#include "ember/engine/renderer/splash.hpp"
#include "ember/engine/renderer/texture_lod.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/sys/window.hpp"

#include "splash/ember.splash.hpp"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace ember::renderer
{
namespace
{

using namespace detail; // backend.hpp's constants, resources and state

// ---- Built-in Shaders -------------------------------------------------------------------------

constexpr u32 kCanvasVertexShader[] = {
#include "shaders/canvas.vert.spv.inc"
};
constexpr u32 kCanvasFragmentShader[] = {
#include "shaders/canvas.frag.spv.inc"
};
constexpr u32 kSpriteVertexShader[] = {
#include "shaders/sprite.vert.spv.inc"
};
constexpr u32 kSpriteFragmentShader[] = {
#include "shaders/sprite.frag.spv.inc"
};
constexpr u32 kPresentVertexShader[] = {
#include "shaders/present.vert.spv.inc"
};
constexpr u32 kPresentFragmentShader[] = {
#include "shaders/present.frag.spv.inc"
};
constexpr u32 kStaticMeshVertexShader[] = {
#include "shaders/static_mesh.vert.spv.inc"
};
constexpr u32 kStaticMeshFragmentShader[] = {
#include "shaders/static_mesh.frag.spv.inc"
};
constexpr u32 kDisplacedVertexShader[] = {
#include "shaders/displaced.vert.spv.inc"
};

// ---- Backend State ----------------------------------------------------------------------------

static BackendState s_state;

// ---- Sizes and formats ------------------------------------------------------------------------

// The drawing size for a display, within what the device can make.
CanvasSize drawing_size(const DisplayConfig& display, CanvasSize current)
{
    CanvasSize size = console_canvas_size(display);

    if (display.pc_resolution == PcResolution::Fixed)
    {
        size = { display.pc_width, display.pc_height };
    }
    else if (display.pc_resolution == PcResolution::Window)
    {
        if (!s_state.windowed)
        {
            size = { s_state.config.width, s_state.config.height }; // Headless: the configured size.
        }
        else
        {
            int width = 0;
            int height = 0;
            glfwGetFramebufferSize(s_state.device.window(), &width, &height);

            // Minimised: keep drawing at the last size.
            size = width > 0 && height > 0 ? CanvasSize{ static_cast<u16>(width), static_cast<u16>(height) } : current;
        }
    }

    const u32 limit = s_state.device.limits().maxImageDimension2D;
    size.width = static_cast<u16>(size.width > limit ? limit : size.width);
    size.height = static_cast<u16>(size.height > limit ? limit : size.height);
    size.width = size.width == 0 ? u16{ 1 } : size.width;
    size.height = size.height == 0 ? u16{ 1 } : size.height;
    return size;
}

// D16 or D32, as asked; the other if the device cannot attach that one. DepthFormat::None has no
// depth image at all (D-72): VK_FORMAT_UNDEFINED, for which the pipelines take no depth state and
// the scene no depth attachment, so draws paint in their order as the PS2's do.
VkFormat choose_depth_format(DepthFormat depth)
{
    if (depth == DepthFormat::None)
    {
        return VK_FORMAT_UNDEFINED;
    }

    const VkFormat wanted = depth == DepthFormat::Depth32 ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_D16_UNORM;
    const VkFormat other = depth == DepthFormat::Depth32 ? VK_FORMAT_D16_UNORM : VK_FORMAT_D32_SFLOAT;

    if (s_state.device.supports_format(wanted, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT))
    {
        return wanted;
    }
    return other;
}

// ---- Pipelines --------------------------------------------------------------------------------

bool create_scene_pipelines(VkFormat depth_format)
{
    // CanvasVertex: f32 x, y, then RGBA8 with alpha already in UNORM scale (kColorAlphaOpaque).
    const vk::VertexAttribute canvas_attributes[] = {
        { 0, VK_FORMAT_R32G32_SFLOAT, static_cast<u32>(offsetof(CanvasVertex, position)) },
        { 1, VK_FORMAT_R8G8B8A8_UNORM, static_cast<u32>(offsetof(CanvasVertex, color)) },
    };

    vk::PipelineDesc canvas;
    canvas.name = "canvas";
    canvas.vertex_shader = kCanvasVertexShader;
    canvas.fragment_shader = kCanvasFragmentShader;
    canvas.vertex_stride = sizeof(CanvasVertex);
    canvas.attributes = canvas_attributes;
    canvas.blend = vk::Blend::GsAlpha;
    canvas.color_format = kTargetFormat;
    canvas.depth_format = depth_format;
    canvas.push_constant_bytes = sizeof(CanvasConstants);

    const vk::DescriptorBinding sprite_bindings[] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT }, // an RGBA texture
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT }, // an indexed one
        { 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT }, // its palette
    };

    vk::PipelineDesc sprite;
    sprite.name = "sprite";
    sprite.vertex_shader = kSpriteVertexShader;
    sprite.fragment_shader = kSpriteFragmentShader;
    sprite.blend = vk::Blend::GsAlpha;
    sprite.color_format = kTargetFormat;
    sprite.depth_format = depth_format;
    sprite.push_constant_bytes = sizeof(SpriteConstants);
    sprite.push_constant_stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    sprite.bindings = sprite_bindings;

    if (!s_state.canvas.create(s_state.device, canvas) || !s_state.sprite.create(s_state.device, sprite))
    {
        return false;
    }

    // StaticMeshVertex as it is; colour RGBA8 UNORM (native, the shader takes it times 255).
    const vk::VertexAttribute mesh_attributes[] = {
        { 0, VK_FORMAT_R32G32B32_SFLOAT, static_cast<u32>(offsetof(StaticMeshVertex, position)) },
        { 1, VK_FORMAT_R32G32B32_SFLOAT, static_cast<u32>(offsetof(StaticMeshVertex, normal)) },
        { 2, VK_FORMAT_R32G32_SFLOAT, static_cast<u32>(offsetof(StaticMeshVertex, uv)) },
        { 3, VK_FORMAT_R8G8B8A8_UNORM, static_cast<u32>(offsetof(StaticMeshVertex, color)) },
    };
    const vk::DescriptorBinding mesh_bindings[] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT }, // an RGBA texture
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT }, // an indexed one
        { 2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT }, // its palette
        { 3, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_VERTEX_BIT },           // the draw's uniforms
    };
    constexpr vk::Blend kBlends[kPassBlends] = { vk::Blend::Opaque, vk::Blend::GsAlpha, vk::Blend::MultiplyDest,
                                                 vk::Blend::Add };
    static_assert(static_cast<u32>(PassBlend::Opaque) == 0 && static_cast<u32>(PassBlend::Alpha) == 1 &&
                      static_cast<u32>(PassBlend::MultiplyDest) == 2 && static_cast<u32>(PassBlend::Add) == 3,
                  "kBlends follows PassBlend");

    // DisplacementPoint as baked: four s16 lanes, read as integers (displaced.vert scales them).
    const vk::VertexAttribute displaced_attributes[] = {
        { 0, VK_FORMAT_R16G16B16A16_SINT, 0 },
    };

    for (u32 blend = 0; blend < kPassBlends; ++blend)
    {
        for (u32 write = 0; write < 2; ++write)
        {
            vk::PipelineDesc mesh;
            mesh.name = "static mesh";
            mesh.vertex_shader = kStaticMeshVertexShader;
            mesh.fragment_shader = kStaticMeshFragmentShader;
            mesh.vertex_stride = sizeof(StaticMeshVertex);
            mesh.attributes = mesh_attributes;
            mesh.blend = kBlends[blend];
            mesh.depth_test = true;
            mesh.depth_write = write != 0;
            mesh.color_format = kTargetFormat;
            mesh.depth_format = depth_format;
            mesh.push_constant_bytes = sizeof(StaticMeshPassConstants);
            mesh.push_constant_stages = VK_SHADER_STAGE_FRAGMENT_BIT;
            mesh.bindings = mesh_bindings;
            if (!s_state.static_mesh[blend][write].create(s_state.device, mesh))
            {
                return false;
            }

            vk::PipelineDesc displaced = mesh;
            displaced.name = "displaced surface";
            displaced.vertex_shader = kDisplacedVertexShader;
            displaced.vertex_stride = sizeof(DisplacementPoint);
            displaced.attributes = displaced_attributes;
            displaced.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
            displaced.primitive_restart = true;
            if (!s_state.displaced[blend][write].create(s_state.device, displaced))
            {
                return false;
            }

            if (blend == static_cast<u32>(PassBlend::Opaque) && write != 0)
            {
                displaced.name = "displaced wire";
                displaced.topology = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
                if (!s_state.displaced_wire.create(s_state.device, displaced))
                {
                    return false;
                }
            }
        }
    }
    return true;
}

// The scene pipelines, retired into `retired` (frames in flight may use them) or destroyed now.
void release_scene_pipelines(vk::DeletionQueue* retired)
{
    if (retired != nullptr)
    {
        s_state.canvas.retire(*retired);
        s_state.sprite.retire(*retired);
    }
    else
    {
        s_state.canvas.destroy(s_state.device);
        s_state.sprite.destroy(s_state.device);
    }
    const auto release = [retired](vk::Pipeline& pipeline)
    {
        if (retired != nullptr)
        {
            pipeline.retire(*retired);
        }
        else
        {
            pipeline.destroy(s_state.device);
        }
    };
    for (u32 blend = 0; blend < kPassBlends; ++blend)
    {
        for (u32 write = 0; write < 2; ++write)
        {
            release(s_state.static_mesh[blend][write]);
            release(s_state.displaced[blend][write]);
        }
    }
    release(s_state.displaced_wire);
    s_state.scene_pipelines = false;
}

bool create_present_pipeline(VkFormat format)
{
    const vk::DescriptorBinding bindings[] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT },
    };

    vk::PipelineDesc present;
    present.name = "present";
    present.vertex_shader = kPresentVertexShader;
    present.fragment_shader = kPresentFragmentShader;
    present.color_format = format;
    present.bindings = bindings;

    s_state.present_format = format;
    return s_state.present.create(s_state.device, present);
}

// ---- The render target ------------------------------------------------------------------------

// Makes the target `size` with the display's depth format. What it replaces goes to `retired`
// (a frame's deletion queue), or is destroyed at once when there is none (init).
bool ensure_target(CanvasSize size, vk::DeletionQueue* retired)
{
    const VkFormat depth_format = choose_depth_format(s_state.display.depth_format);

    if (s_state.color.valid() && s_state.color.width() == size.width && s_state.color.height() == size.height &&
        s_state.depth_format == depth_format && s_state.scene_pipelines)
    {
        return true;
    }

    if (retired != nullptr)
    {
        s_state.color.retire(*retired);
        s_state.depth.retire(*retired);
    }
    else
    {
        s_state.color.destroy(s_state.device);
        s_state.depth.destroy(s_state.device);
    }

    if (depth_format != s_state.depth_format || !s_state.scene_pipelines)
    {
        release_scene_pipelines(retired);

        s_state.depth_format = depth_format;
        s_state.scene_pipelines = create_scene_pipelines(depth_format);
        if (!s_state.scene_pipelines)
        {
            return false;
        }
    }

    vk::ImageDesc color;
    color.width = size.width;
    color.height = size.height;
    color.format = kTargetFormat;
    color.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;

    vk::ImageDesc depth;
    depth.width = size.width;
    depth.height = size.height;
    depth.format = depth_format;
    depth.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;

    const bool has_depth = depth_format != VK_FORMAT_UNDEFINED;
    if (!s_state.color.create(s_state.device, color) || (has_depth && !s_state.depth.create(s_state.device, depth)))
    {
        log::error(log::Channel::Renderer, "Render target %ux%u could not be created", static_cast<u32>(size.width),
                   static_cast<u32>(size.height));
        return false;
    }

    log::info(log::Channel::Renderer, "Drawing at %ux%u, depth %s", static_cast<u32>(size.width),
              static_cast<u32>(size.height),
              !has_depth                             ? "none"
              : depth_format == VK_FORMAT_D32_SFLOAT ? "D32"
                                                     : "D16");
    return true;
}

bool ensure_readback(VkDeviceSize bytes)
{
    if (s_state.readback.valid() && s_state.readback.size() >= bytes)
    {
        return true;
    }

    // Only ever used by a capture, which waits for its copy: nothing in flight reads it now.
    s_state.readback.destroy(s_state.device);
    return s_state.readback.create(s_state.device, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, vk::MemoryUsage::Readback);
}

// The target's pixels, after a recorded copy into the readback buffer has finished.
void convert_capture(Image& out)
{
    const u32 width = s_state.color.width();
    const u32 height = s_state.color.height();
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(width) * height * 4;

    out.allocate(width, height);
    if (!out.valid())
    {
        out.reset();
        return;
    }

    s_state.readback.invalidate(s_state.device, 0, bytes);
    vk::rgba8_to_rgb8(s_state.readback.bytes().first(static_cast<usize>(bytes)), out.pixels());
}

// ---- Recording --------------------------------------------------------------------------------

f32 to_unorm(u8 value)
{
    return static_cast<f32>(value) / 255.0f;
}

void set_viewport(VkCommandBuffer command_buffer, u32 x, u32 y, u32 width, u32 height)
{
    VkViewport viewport = {};
    viewport.x = static_cast<f32>(x);
    viewport.y = static_cast<f32>(y);
    viewport.width = static_cast<f32>(width);
    viewport.height = static_cast<f32>(height);
    viewport.maxDepth = 1.0f;

    VkRect2D scissor = {};
    scissor.offset = { static_cast<s32>(x), static_cast<s32>(y) };
    scissor.extent = { width, height };

    vkCmdSetViewport(command_buffer, 0, 1, &viewport);
    vkCmdSetScissor(command_buffer, 0, 1, &scissor);
}

// Opens rendering into the target, cleared to `clear` and far depth (0, as the GS clears it).
void begin_scene(VkCommandBuffer command_buffer, Color clear)
{
    s_state.color.transition(command_buffer, vk::ImageState::ColorAttachment);
    const bool has_depth = s_state.depth.valid();
    if (has_depth)
    {
        s_state.depth.transition(command_buffer, vk::ImageState::DepthAttachment);
    }

    VkRenderingAttachmentInfoKHR color = {};
    color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR;
    color.imageView = s_state.color.view();
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color.float32[0] = to_unorm(clear.r);
    color.clearValue.color.float32[1] = to_unorm(clear.g);
    color.clearValue.color.float32[2] = to_unorm(clear.b);
    color.clearValue.color.float32[3] = 1.0f;

    VkRenderingAttachmentInfoKHR depth = {};
    depth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR;
    depth.imageView = s_state.depth.view();
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    depth.clearValue.depthStencil.depth = 0.0f;

    VkRenderingInfoKHR rendering = {};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO_KHR;
    rendering.renderArea.extent = { s_state.color.width(), s_state.color.height() };
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;
    rendering.pDepthAttachment = has_depth ? &depth : nullptr;

    vkCmdBeginRenderingKHR(command_buffer, &rendering);
    set_viewport(command_buffer, 0, 0, s_state.color.width(), s_state.color.height());
}

void reset_sprite_binding();

// The frame's triangles, uploaded once; each run drawn from its first vertex.
void record_triangles(vk::FrameContext& frame, const vk::UploadSpan& vertices, u32 first, u32 count)
{
    CanvasConstants constants;
    constants.pixel_to_ndc[0] = 2.0f / static_cast<f32>(s_state.color.width());
    constants.pixel_to_ndc[1] = 2.0f / static_cast<f32>(s_state.color.height());

    const VkCommandBuffer command_buffer = frame.command_buffer();
    vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s_state.canvas.handle());
    reset_sprite_binding();
    vkCmdPushConstants(command_buffer, s_state.canvas.layout(), VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(constants),
                       &constants);
    vkCmdBindVertexBuffers(command_buffer, 0, 1, &vertices.buffer, &vertices.offset);
    vkCmdDraw(command_buffer, count, 1, first, 0);
}

void write_image_descriptor(VkDescriptorSet set, u32 binding, const vk::Image& image, VkSampler sampler)
{
    VkDescriptorImageInfo info = {};
    info.sampler = sampler;
    info.imageView = image.view();
    info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet write = {};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &info;
    vkUpdateDescriptorSets(s_state.device.handle(), 1, &write, 0, nullptr);
}

// What the sprite pipeline has bound in the frame being recorded: a run of sprites with the same
// images (a line of text) shares one descriptor set and one bind. reset_sprite_binding() at every
// frame's start, and after anything else binds a pipeline.
struct SpriteBinding
{
    bool pipeline_bound = false;
    VkImageView rgba = VK_NULL_HANDLE;
    VkImageView indices = VK_NULL_HANDLE;
    VkImageView palette = VK_NULL_HANDLE;
};

static SpriteBinding s_sprite_binding;

void reset_sprite_binding()
{
    s_sprite_binding = {};
}

// One sprite: `rgba` or `indices` and `palette` (unused ones get the placeholders), its constants.
void record_sprite(vk::FrameContext& frame, const SpriteConstants& constants, const vk::Image* rgba,
                   const vk::Image* indices, const vk::Image* palette)
{
    const vk::Image& rgba_image = rgba != nullptr ? *rgba : s_state.unused_rgba;
    const vk::Image& index_image = indices != nullptr ? *indices : s_state.unused_indices;
    const vk::Image& palette_image = palette != nullptr ? *palette : s_state.unused_rgba;

    const VkCommandBuffer command_buffer = frame.command_buffer();
    if (!s_sprite_binding.pipeline_bound)
    {
        vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s_state.sprite.handle());
        s_sprite_binding.pipeline_bound = true;
        s_sprite_binding.rgba = VK_NULL_HANDLE; // the set binds again with the pipeline
    }

    if (s_sprite_binding.rgba != rgba_image.view() || s_sprite_binding.indices != index_image.view() ||
        s_sprite_binding.palette != palette_image.view())
    {
        const VkDescriptorSet set = frame.allocate_set(s_state.device, s_state.sprite.set_layout());
        const VkSampler sampler = s_state.device.nearest_sampler(); // texels are fetched, never filtered
        write_image_descriptor(set, 0, rgba_image, sampler);
        write_image_descriptor(set, 1, index_image, sampler);
        write_image_descriptor(set, 2, palette_image, sampler);
        vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s_state.sprite.layout(), 0, 1, &set, 0,
                                nullptr);
        s_sprite_binding.rgba = rgba_image.view();
        s_sprite_binding.indices = index_image.view();
        s_sprite_binding.palette = palette_image.view();
    }

    vkCmdPushConstants(command_buffer, s_state.sprite.layout(),
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants), &constants);
    vkCmdDraw(command_buffer, 6, 1, 0, 0);
}

// A texture's texels into its image, outside a frame: Rgba32 and Indexed8 as they are; Indexed4 a
// byte an index; Rgba5551 as RGBA8 in the GS scale, as the GS reads PSMCT16 through TEXA (each
// channel's 5 bits shifted up 3, A 1 as 0x80 and A 0 as 0).
// The bytes a texel of `format` takes in its Vulkan image: an index (R8_UINT) or RGBA8.
usize image_texel_bytes(TextureFormat format)
{
    return is_indexed(format) ? 1u : 4u;
}

// `count` texels of `format` as they come (TextureDesc's layout) into the image's: Indexed4 to a
// byte an index, Rgba5551 to RGBA8 (each channel << 3, alpha 0x80 or 0, as the GS's TEXA reads
// it), the others as they are.
void expand_texels(TextureFormat format, usize count, const u8* in, u8* out)
{
    switch (format)
    {
    case TextureFormat::Rgba32: std::memcpy(out, in, count * 4); return;
    case TextureFormat::Indexed8: std::memcpy(out, in, count); return;
    case TextureFormat::Indexed4:
        for (usize i = 0; i < count; ++i)
        {
            const u8 pair = in[i / 2];
            out[i] = (i & 1) != 0 ? static_cast<u8>(pair >> 4) : static_cast<u8>(pair & 0x0F);
        }
        return;
    case TextureFormat::Rgba5551:
        for (usize i = 0; i < count; ++i)
        {
            const u32 texel = static_cast<u32>(in[i * 2]) | static_cast<u32>(in[i * 2 + 1]) << 8;
            out[i * 4 + 0] = static_cast<u8>((texel & 0x1Fu) << 3);
            out[i * 4 + 1] = static_cast<u8>(((texel >> 5) & 0x1Fu) << 3);
            out[i * 4 + 2] = static_cast<u8>(((texel >> 10) & 0x1Fu) << 3);
            out[i * 4 + 3] = (texel & 0x8000u) != 0 ? 0x80 : 0x00;
        }
        return;
    }
}

bool upload_texels(Texture& texture, const TextureDesc& desc)
{
    if (desc.format == TextureFormat::Rgba32 || desc.format == TextureFormat::Indexed8)
    {
        return s_state.uploads.upload_image(texture.image, desc.pixels);
    }

    const usize texels = static_cast<usize>(desc.width) * desc.height;
    const usize bytes = texels * image_texel_bytes(desc.format);
    const mem::UniquePtr<u8[]> expanded = mem::make_unique<u8[]>(mem::Tag::Textures, bytes);
    expand_texels(desc.format, texels, desc.pixels.data(), expanded.get());
    return s_state.uploads.upload_image(texture.image, { expanded.get(), bytes });
}

assets::decode::GsPsm gs_psm_of(TextureFormat format)
{
    switch (format)
    {
    case TextureFormat::Rgba32: return assets::decode::GsPsm::Ct32;
    case TextureFormat::Indexed8: return assets::decode::GsPsm::T8;
    case TextureFormat::Indexed4: return assets::decode::GsPsm::T4;
    case TextureFormat::Rgba5551: return assets::decode::GsPsm::Ct16;
    }
    return assets::decode::GsPsm::Ct32;
}

// A cooked texture's levels, from its upload as the GS would hold it: the rectangles written into
// a memory image as PSMCT32 at DBW 1, each level read from it at its TBP and TBW (gs_swizzle),
// then expanded as a runtime texture's texels are. Every level packed, level 0 first.
bool upload_cooked_texels(Texture& texture, const CookedTextureDesc& desc)
{
    using namespace assets::decode;

    const usize memory_bytes = static_cast<usize>(desc.blocks) * kGsBlockBytes;
    const mem::UniquePtr<u8[]> memory = mem::make_unique<u8[]>(mem::Tag::Textures, memory_bytes);
    const std::span<u8> image{ memory.get(), memory_bytes };

    for (const assets::TextureRect& rect : desc.rects)
    {
        const u8* words = desc.upload.data() + static_cast<usize>(rect.qword_offset) * 16u;
        for (u32 y = 0; y < rect.height; ++y)
        {
            for (u32 x = 0; x < rect.width; ++x)
            {
                u32 word;
                std::memcpy(&word, words, 4);
                words += 4;
                if (!write_gs_pixel(image, GsPsm::Ct32, rect.block, 1, rect.x + x, rect.y + y, word)) [[unlikely]]
                {
                    return false;
                }
            }
        }
    }

    const GsPsm psm = gs_psm_of(desc.format);
    usize total = 0;
    usize largest = 0;
    for (const assets::TextureLevel& level : desc.levels)
    {
        const usize texels = static_cast<usize>(level.width) * level.height;
        total += texels * image_texel_bytes(desc.format);
        largest = std::max(largest, linear_bytes(psm, level.width, level.height));
    }

    const mem::UniquePtr<u8[]> out = mem::make_unique<u8[]>(mem::Tag::Textures, total);
    const mem::UniquePtr<u8[]> linear = mem::make_unique<u8[]>(mem::Tag::Textures, largest);
    usize at = 0;
    for (const assets::TextureLevel& level : desc.levels)
    {
        const usize texels = static_cast<usize>(level.width) * level.height;
        const std::span<u8> level_texels{ linear.get(), linear_bytes(psm, level.width, level.height) };
        if (!decode_level(image, psm, level.block, level.buffer_width, level.width, level.height, level_texels))
            [[unlikely]]
        {
            return false;
        }
        expand_texels(desc.format, texels, level_texels.data(), out.get() + at);
        at += texels * image_texel_bytes(desc.format);
    }

    return s_state.uploads.upload_image(texture.image, { out.get(), total });
}

SpriteConstants sprite_constants(const Rect& dst, const Rect& uv, f32 texture_width, f32 texture_height)
{
    SpriteConstants constants = {};
    constants.rect[0] = dst.x;
    constants.rect[1] = dst.y;
    constants.rect[2] = dst.width;
    constants.rect[3] = dst.height;
    constants.uv[0] = uv.x;
    constants.uv[1] = uv.y;
    constants.uv[2] = uv.width;
    constants.uv[3] = uv.height;
    constants.color[0] = 1.0f;
    constants.color[1] = 1.0f;
    constants.color[2] = 1.0f;
    constants.color[3] = 1.0f;
    constants.pixel_to_ndc[0] = 2.0f / static_cast<f32>(s_state.color.width());
    constants.pixel_to_ndc[1] = 2.0f / static_cast<f32>(s_state.color.height());
    constants.texture_size[0] = texture_width;
    constants.texture_size[1] = texture_height;
    constants.mode[2] = 1; // clamp
    constants.mode[3] = 1;
    constants.mip[0] = 1; // one level
    return constants;
}

void record_canvas_sprite(vk::FrameContext& frame, const DrawSprite& sprite)
{
    const Texture* texture = sprite.texture != kNoTexture ? &s_state.textures[sprite.texture] : nullptr;
    const f32 width = texture != nullptr ? static_cast<f32>(texture->image.width()) : 1.0f;
    const f32 height = texture != nullptr ? static_cast<f32>(texture->image.height()) : 1.0f;

    SpriteConstants constants = sprite_constants(sprite.dst, sprite.uv, width, height);
    constants.color[0] = to_unorm(sprite.color.r);
    constants.color[1] = to_unorm(sprite.color.g);
    constants.color[2] = to_unorm(sprite.color.b);
    constants.color[3] = to_unorm(sprite.color.a);
    constants.mode[0] = texture == nullptr ? kSpriteUntextured : texture->indexed ? kSpriteIndexed : kSpriteRgba;
    constants.mode[1] = sprite.filter == TextureFilter::Bilinear ? 1 : 0;
    constants.mode[2] = sprite.address_u == TextureAddress::Clamp ? 1 : 0;
    constants.mode[3] = sprite.address_v == TextureAddress::Clamp ? 1 : 0;

    // A mipmapped sprite's level: its texels a pixel (Q = 1, so LOD = K), as the GS's.
    constants.mip[0] = sprite.levels;
    if (sprite.levels > 1 && sprite.mip_filter != MipFilter::None)
    {
        constants.mip[1] = static_cast<s32>(sprite.mip_filter);
        constants.mip[2] = sprite_lod_k(sprite.uv, sprite.dst.width, sprite.dst.height);
    }

    if (texture == nullptr)
    {
        record_sprite(frame, constants, nullptr, nullptr, nullptr);
    }
    else if (texture->indexed)
    {
        record_sprite(frame, constants, nullptr, &texture->image, &s_state.palettes[sprite.palette].image);
    }
    else
    {
        record_sprite(frame, constants, &texture->image, nullptr, nullptr);
    }
}

// The canvas in its order.
void record_canvas(vk::FrameContext& frame, const FrameData& data)
{
    vk::UploadSpan vertices;
    if (!data.vertices.empty())
    {
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(data.vertices.size_bytes());
        vertices = frame.allocate(bytes, 16);
        if (!vertices.valid())
        {
            log::warning(log::Channel::Renderer, "Frame upload buffer full: canvas triangles dropped");
        }
        else
        {
            std::memcpy(vertices.bytes.data(), data.vertices.data(), static_cast<usize>(bytes));
        }
    }

    for (const CanvasCommand& command : data.commands)
    {
        if (command.type == CanvasCommandType::Triangles)
        {
            if (vertices.valid())
            {
                record_triangles(frame, vertices, command.first, command.count);
            }
            continue;
        }
        for (u32 i = command.first; i < command.first + command.count; ++i)
        {
            record_canvas_sprite(frame, data.sprites[i]);
        }
    }
}

// ---- Static meshes ----------------------------------------------------------------------------

void write_buffer_descriptor(VkDescriptorSet set, u32 binding, const vk::UploadSpan& span, VkDeviceSize bytes)
{
    VkDescriptorBufferInfo info = {};
    info.buffer = span.buffer;
    info.offset = span.offset;
    info.range = bytes;

    VkWriteDescriptorSet write = {};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    write.pBufferInfo = &info;
    vkUpdateDescriptorSets(s_state.device.handle(), 1, &write, 0, nullptr);
}

Vec4 vec4(const Vec3& v, f32 w)
{
    return { v.x, v.y, v.z, w };
}

StaticMeshUniforms static_mesh_uniforms(const DrawMesh& draw, const FrameData& data)
{
    const ModelLights lights = to_model_space(*data.lights, draw.transform);

    StaticMeshUniforms uniforms = {};
    uniforms.model_view_projection = draw.transform * data.view_projection;
    uniforms.up = vec4(lights.up, 0.0f);
    uniforms.ground = vec4(lights.ground, 0.0f);
    uniforms.sky_delta = vec4(lights.sky_delta, 0.0f);
    uniforms.to_light = vec4(lights.to_light, 0.0f);
    uniforms.directional = vec4(lights.directional, 0.0f);
    for (u32 i = 0; i < kMaxPointLights; ++i)
    {
        uniforms.point_position[i] = vec4(lights.points[i].position, lights.points[i].inv_radius_sq);
        uniforms.point_color[i] = vec4(lights.points[i].color, 0.0f);
    }
    uniforms.material = material_scale(draw.color);
    return uniforms;
}

DisplacedUniforms displaced_uniforms(const DrawMesh& draw, const FrameData& data)
{
    const DisplacedSurface& surface = s_state.surfaces[draw.mesh];
    const DisplacedShape shape = displaced_shape(surface.desc, draw.displacement.height, draw.displacement.quads);

    DisplacedUniforms uniforms = {};
    uniforms.lit = static_mesh_uniforms(draw, data);
    uniforms.lit.material = displaced_material_scale(draw.color);
    uniforms.origin = vec4(shape.origin, 0.0f);
    uniforms.step_u = vec4(shape.step_u, 0.0f);
    uniforms.step_v = vec4(shape.step_v, 0.0f);
    uniforms.displace = vec4(shape.displace, 0.0f);
    uniforms.slope_u = vec4(shape.slope_u, 0.0f);
    uniforms.slope_v = vec4(shape.slope_v, 0.0f);
    uniforms.normal = vec4(shape.normal, 0.0f);
    uniforms.grid = { static_cast<f32>(shape.points), shape.st_step, 0.0f, 0.0f };
    return uniforms;
}

// One pass of a 3D draw: its pipeline, its images and uniforms, its constants, the indexed draw.
void record_pass(vk::FrameContext& frame, const vk::Pipeline& pipeline, const DrawPass& pass,
                 const vk::UploadSpan& uniforms, VkDeviceSize uniform_bytes, u32 index_count, f32 pixel_scale)
{
    const VkCommandBuffer command_buffer = frame.command_buffer();
    const VkSampler sampler = s_state.device.nearest_sampler(); // texels are fetched, never filtered
    vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());

    const Texture* texture = pass.texture != kNoTexture ? &s_state.textures[pass.texture] : nullptr;
    const vk::Image& rgba = texture != nullptr && !texture->indexed ? texture->image : s_state.unused_rgba;
    const vk::Image& indices = texture != nullptr && texture->indexed ? texture->image : s_state.unused_indices;
    const vk::Image& palette =
        texture != nullptr && texture->indexed ? s_state.palettes[pass.palette].image : s_state.unused_rgba;

    const VkDescriptorSet set = frame.allocate_set(s_state.device, pipeline.set_layout());
    write_image_descriptor(set, 0, rgba, sampler);
    write_image_descriptor(set, 1, indices, sampler);
    write_image_descriptor(set, 2, palette, sampler);
    write_buffer_descriptor(set, 3, uniforms, uniform_bytes);
    vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.layout(), 0, 1, &set, 0, nullptr);

    StaticMeshPassConstants constants = {};
    constants.texture_mode[0] = texture == nullptr ? kSpriteUntextured
                                : texture->indexed ? kSpriteIndexed
                                                   : kSpriteRgba;
    constants.texture_mode[1] = pass.filter == TextureFilter::Bilinear ? 1 : 0;
    constants.texture_mode[2] = pass.address_u == TextureAddress::Clamp ? 1 : 0;
    constants.texture_mode[3] = pass.address_v == TextureAddress::Clamp ? 1 : 0;
    constants.pass_mode[0] = pass.function == TextureFunction::Decal ? 1 : 0;
    constants.pass_mode[1] = static_cast<s32>(pass.blend);
    constants.texture_size_fix[0] = texture != nullptr ? static_cast<f32>(texture->image.width()) : 1.0f;
    constants.texture_size_fix[1] = texture != nullptr ? static_cast<f32>(texture->image.height()) : 1.0f;
    constants.texture_size_fix[2] = static_cast<f32>(pass.fix) / 128.0f;

    // A mipmapped texture's K: the pass's texels a unit against the target's pixels a unit at w = 1.
    constants.mip[0] = pass.levels;
    if (texture != nullptr && pass.levels > 1 && pass.mip_filter != MipFilter::None)
    {
        constants.mip[1] = static_cast<s32>(pass.mip_filter);
        constants.mip[2] = mesh_lod_k(pass.texel_density_log2, pixel_scale);
    }
    vkCmdPushConstants(command_buffer, pipeline.layout(), VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants),
                       &constants);

    vkCmdDrawIndexed(command_buffer, index_count, 1, 0, 0, 0);
}

// The frame's 3D draws, in order, each pass with its pipeline (the first pass writes depth, the
// others test it equal: static_mesh.frag). A displaced surface draws its level's strips over its
// points (displaced.vert); in wire mode, its first pass as line strips.
void record_meshes(vk::FrameContext& frame, const FrameData& data)
{
    if (data.draws.empty())
    {
        return;
    }

    const VkCommandBuffer command_buffer = frame.command_buffer();
    const VkDeviceSize alignment = s_state.device.limits().minUniformBufferOffsetAlignment;
    const VkDeviceSize uniform_alignment = alignment > 16 ? alignment : 16;

    // The target's pixels a unit at w = 1, for mipmapped textures' K (texture_lod.hpp).
    const f32 pixel_scale = data.focal_y * 0.5f * static_cast<f32>(s_state.color.height());

    for (const DrawMesh& draw : data.draws)
    {
        EMBER_ASSERT(!draw.passes.empty());
        const bool displaced = draw.kind == MeshKind::Displaced;
        const VkDeviceSize uniform_bytes = displaced ? sizeof(DisplacedUniforms) : sizeof(StaticMeshUniforms);

        const vk::UploadSpan uniforms = frame.allocate(uniform_bytes, uniform_alignment);
        if (!uniforms.valid())
        {
            log::warning(log::Channel::Renderer, "Frame upload buffer full: 3D draws dropped");
            return;
        }

        const VkDeviceSize vertex_offset = 0;
        if (!displaced)
        {
            const StaticMesh& mesh = s_state.meshes[draw.mesh];
            EMBER_ASSERT(mesh.live);
            const StaticMeshUniforms values = static_mesh_uniforms(draw, data);
            std::memcpy(uniforms.bytes.data(), &values, sizeof(values));

            const VkBuffer vertex_buffer = mesh.vertices.handle();
            vkCmdBindVertexBuffers(command_buffer, 0, 1, &vertex_buffer, &vertex_offset);
            vkCmdBindIndexBuffer(command_buffer, mesh.indices.handle(), 0, VK_INDEX_TYPE_UINT16);
            for (u32 p = 0; p < draw.passes.size(); ++p)
            {
                const DrawPass& pass = draw.passes[p];
                record_pass(frame, s_state.static_mesh[static_cast<u32>(pass.blend)][p == 0 ? 1 : 0], pass, uniforms,
                            uniform_bytes, mesh.index_count, pixel_scale);
            }
            continue;
        }

        const DisplacedSurface& surface = s_state.surfaces[draw.mesh];
        EMBER_ASSERT(surface.live);
        const DisplacedUniforms values = displaced_uniforms(draw, data);
        std::memcpy(uniforms.bytes.data(), &values, sizeof(values));

        const u32 level = displacement_level(draw.displacement.quads);
        const VkBuffer vertex_buffer = surface.points[level].handle();
        vkCmdBindVertexBuffers(command_buffer, 0, 1, &vertex_buffer, &vertex_offset);
        vkCmdBindIndexBuffer(command_buffer, s_state.levels[level].indices.handle(), 0, VK_INDEX_TYPE_UINT16);
        const u32 index_count = s_state.levels[level].index_count;
        if (draw.displacement.wire)
        {
            record_pass(frame, s_state.displaced_wire, draw.passes[0], uniforms, uniform_bytes, index_count,
                        pixel_scale);
            continue;
        }
        for (u32 p = 0; p < draw.passes.size(); ++p)
        {
            const DrawPass& pass = draw.passes[p];
            record_pass(frame, s_state.displaced[static_cast<u32>(pass.blend)][p == 0 ? 1 : 0], pass, uniforms,
                        uniform_bytes, index_count, pixel_scale);
        }
    }

    // Another pipeline was bound: the sprites bind theirs again.
    reset_sprite_binding();
}

// The palettes updated since the last frame, into their images (before the frame renders).
void upload_palettes()
{
    for (Palette& palette : s_state.palettes)
    {
        if (!palette.live || !palette.dirty)
        {
            continue;
        }
        const std::span<const u8> bytes{ static_cast<const u8*>(static_cast<const void*>(palette.colors)),
                                         sizeof(palette.colors) };
        if (s_state.uploads.upload_image(palette.image, bytes))
        {
            palette.dirty = false;
        }
    }
}

// The splash's images, uploaded at init and released once it has been drawn.
struct SplashTextures
{
    vk::Image indices; // R8_UINT, kSplashWidth x kSplashHeight
    vk::Image palette; // RGBA8, 256 x 1, linear order, GS-scale alpha
};

bool upload_splash(const SplashImage& splash, SplashTextures& textures)
{
    vk::ImageDesc indices;
    indices.width = kSplashWidth;
    indices.height = kSplashHeight;
    indices.format = VK_FORMAT_R8_UINT;
    indices.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    vk::ImageDesc palette;
    palette.width = kPaletteColors;
    palette.height = 1;
    palette.format = VK_FORMAT_R8G8B8A8_UNORM;
    palette.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    if (!textures.indices.create(s_state.device, indices) || !textures.palette.create(s_state.device, palette))
    {
        return false;
    }

    // The GS CLUT is in CSM1 order: linear order for the shader, alpha left in the GS scale.
    u32 colours[kPaletteColors];
    for (u32 i = 0; i < kPaletteColors; ++i)
    {
        colours[i] = splash.palette[vk::csm1_index(i)];
    }

    const std::span<const u8> index_bytes{ splash.indices, kSplashWidth * kSplashHeight };
    const std::span<const u8> palette_bytes{ static_cast<const u8*>(static_cast<const void*>(colours)),
                                             sizeof(colours) };
    return s_state.uploads.upload_image(textures.indices, index_bytes) &&
           s_state.uploads.upload_image(textures.palette, palette_bytes);
}

// The splash, centred at a whole multiple of its size (1 at the PS2's canvas), as the PS2 draws it.
void record_splash(vk::FrameContext& frame, const SplashTextures& textures)
{
    const u32 width = s_state.color.width();
    const u32 height = s_state.color.height();

    u32 scale = width / kSplashReferenceWidth < height / kSplashReferenceHeight ? width / kSplashReferenceWidth
                                                                                : height / kSplashReferenceHeight;
    scale = scale == 0 ? 1 : scale;

    const s32 splash_width = static_cast<s32>(kSplashWidth * scale);
    const s32 splash_height = static_cast<s32>(kSplashHeight * scale);

    Rect dst;
    dst.x = static_cast<f32>((static_cast<s32>(width) - splash_width) / 2);
    dst.y = static_cast<f32>((static_cast<s32>(height) - splash_height) / 2);
    dst.width = static_cast<f32>(splash_width);
    dst.height = static_cast<f32>(splash_height);
    const Rect uv{ 0.0f, 0.0f, static_cast<f32>(kSplashWidth), static_cast<f32>(kSplashHeight) };

    SpriteConstants constants =
        sprite_constants(dst, uv, static_cast<f32>(kSplashWidth), static_cast<f32>(kSplashHeight));
    constants.mode[0] = kSpriteIndexed;
    record_sprite(frame, constants, nullptr, &textures.indices, &textures.palette);
}

// The target into the swapchain image, fitted and letterboxed.
void record_present(vk::FrameContext& frame, u32 image_index)
{
    const VkCommandBuffer command_buffer = frame.command_buffer();
    const VkImage image = s_state.swapchain.image(image_index);
    const VkExtent2D extent = s_state.swapchain.extent();

    vk::transition(command_buffer, image, VK_IMAGE_ASPECT_COLOR_BIT, vk::ImageState::Undefined,
                   vk::ImageState::ColorAttachment);

    VkRenderingAttachmentInfoKHR color = {};
    color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR;
    color.imageView = s_state.swapchain.view(image_index);
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; // The bars.
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.clearValue.color.float32[3] = 1.0f;

    VkRenderingInfoKHR rendering = {};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO_KHR;
    rendering.renderArea.extent = extent;
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color;

    vkCmdBeginRenderingKHR(command_buffer, &rendering);

    const vk::FitRect fit = vk::fit_nearest(s_state.color.width(), s_state.color.height(), extent.width, extent.height);
    if (fit.width > 0 && fit.height > 0)
    {
        const VkDescriptorSet set = frame.allocate_set(s_state.device, s_state.present.set_layout());
        write_image_descriptor(set, 0, s_state.color, s_state.device.nearest_sampler());

        set_viewport(command_buffer, fit.x, fit.y, fit.width, fit.height);
        vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s_state.present.handle());
        vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s_state.present.layout(), 0, 1, &set,
                                0, nullptr);
        vkCmdDraw(command_buffer, 3, 1, 0, 0);
    }

    vkCmdEndRenderingKHR(command_buffer);
    vk::transition(command_buffer, image, VK_IMAGE_ASPECT_COLOR_BIT, vk::ImageState::ColorAttachment,
                   vk::ImageState::Present);
}

// One frame: the canvas (or the splash) into the target, an optional capture, then the present.
void render_frame(const FrameData* data, const SplashTextures* splash, Color clear, Image* capture, CanvasSize size)
{
    vk::FrameContext& frame = s_state.frames.begin(s_state.device);
    s_state.uploads.begin_frame(frame);
    const VkCommandBuffer command_buffer = frame.command_buffer();

    upload_palettes();
    reset_sprite_binding();
    const bool target_ready = ensure_target(size, &frame.deletions());
    if (target_ready)
    {
        begin_scene(command_buffer, clear);
        if (data != nullptr)
        {
            record_meshes(frame, *data); // 3D first, then the canvas over it, never depth tested
            record_canvas(frame, *data);
        }
        if (splash != nullptr)
        {
            record_splash(frame, *splash);
        }
        vkCmdEndRenderingKHR(command_buffer);
    }
    s_state.uploads.end_frame();

    // The copy is recorded now and read once the frame has finished.
    const bool capturing =
        capture != nullptr && target_ready &&
        ensure_readback(static_cast<VkDeviceSize>(s_state.color.width()) * s_state.color.height() * 4);
    if (capturing)
    {
        vk::record_image_to_buffer(command_buffer, s_state.color, s_state.readback);
    }

    // Recreate the present pipeline if a recreated swapchain changed format (rare).
    u32 image_index = 0;
    bool presenting = target_ready && s_state.windowed &&
                      s_state.swapchain.acquire(s_state.device, frame.image_available(), &image_index);
    if (presenting && s_state.swapchain.format() != s_state.present_format)
    {
        s_state.present.retire(frame.deletions());
        presenting = create_present_pipeline(s_state.swapchain.format());
    }

    if (target_ready)
    {
        s_state.color.transition(command_buffer, vk::ImageState::ShaderRead);
    }
    if (presenting)
    {
        record_present(frame, image_index);
    }

    s_state.frames.submit(s_state.device, presenting ? frame.image_available() : VK_NULL_HANDLE,
                          presenting ? s_state.swapchain.render_finished(image_index) : VK_NULL_HANDLE);
    if (presenting)
    {
        s_state.swapchain.present(s_state.device, image_index);
    }

    if (capture != nullptr)
    {
        if (capturing)
        {
            s_state.frames.wait_last_submit(s_state.device);
            convert_capture(*capture);
        }
        else
        {
            capture->reset();
        }
    }

    // Minimised: FIFO no longer paces the loop.
    if (s_state.windowed && !presenting)
    {
        sys::sleep_us(kMinimisedSleepUs);
    }
}

// Each level's strips over a surface's grid of points: every patch's rows, top and bottom points
// alternating (the diagonal VU1's strips have), a restart after each row.
bool create_displaced_levels()
{
    for (u32 level = 0; level < kDisplacementLevels; ++level)
    {
        const u32 quads = 1u << level;
        const u32 points = kDisplacementPatches * quads + 1;
        const u32 count = kDisplacementPatches * kDisplacementPatches * quads * (2 * (quads + 1) + 1);

        Array<u16> indices;
        if (!indices.init(count, mem::Tag::Renderer))
        {
            return false;
        }
        for (u32 py = 0; py < kDisplacementPatches; ++py)
        {
            for (u32 px = 0; px < kDisplacementPatches; ++px)
            {
                for (u32 row = 0; row < quads; ++row)
                {
                    const u32 top = (py * quads + row) * points + px * quads;
                    for (u32 i = 0; i <= quads; ++i)
                    {
                        indices.push_back(static_cast<u16>(top + i));
                        indices.push_back(static_cast<u16>(top + points + i));
                    }
                    indices.push_back(kRestartIndex);
                }
            }
        }

        DisplacedLevel& out = s_state.levels[level];
        const std::span<const u8> bytes{ static_cast<const u8*>(static_cast<const void*>(indices.data())),
                                         indices.size() * sizeof(u16) };
        if (!out.indices.create(s_state.device, bytes.size(),
                                VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                vk::MemoryUsage::Gpu) ||
            !s_state.uploads.upload_buffer(out.indices, 0, bytes))
        {
            log::error(log::Channel::Renderer, "Displaced surfaces' index buffers could not be created");
            return false;
        }
        out.index_count = static_cast<u32>(indices.size());
    }
    return true;
}

// The textures' and palettes' slots, and the placeholders bound for what a sprite does not use.
bool create_texture_storage(const Config& config)
{
    if (!s_state.textures.init(config.max_textures, mem::Tag::Textures) ||
        !s_state.palettes.init(config.max_palettes, mem::Tag::Textures) ||
        !s_state.meshes.init(config.max_static_meshes, mem::Tag::Renderer) ||
        !s_state.surfaces.init(config.max_displaced_surfaces, mem::Tag::Renderer))
    {
        return false;
    }
    s_state.textures.resize(config.max_textures);
    s_state.palettes.resize(config.max_palettes);
    s_state.meshes.resize(config.max_static_meshes);
    s_state.surfaces.resize(config.max_displaced_surfaces);
    if (!create_displaced_levels())
    {
        return false;
    }

    vk::ImageDesc rgba;
    rgba.width = 1;
    rgba.height = 1;
    rgba.format = VK_FORMAT_R8G8B8A8_UNORM;
    rgba.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    vk::ImageDesc indices = rgba;
    indices.format = VK_FORMAT_R8_UINT;

    const u32 zero = 0;
    const std::span<const u8> bytes{ static_cast<const u8*>(static_cast<const void*>(&zero)), sizeof(zero) };
    return s_state.unused_rgba.create(s_state.device, rgba) && s_state.unused_indices.create(s_state.device, indices) &&
           s_state.uploads.upload_image(s_state.unused_rgba, bytes) &&
           s_state.uploads.upload_image(s_state.unused_indices, bytes.first(1));
}

} // namespace

// ---- Backend ----------------------------------------------------------------------------------

bool Backend::init(const Config& config, sys::Window& window)
{
    EMBER_VERIFY_MSG(!m_initialized, "renderer backend initialized twice");

    s_state.config = config;
    s_state.display = config.display;
    s_state.display_pending = false;
    s_state.depth_format = VK_FORMAT_UNDEFINED;

    vk::DeviceConfig device;
    device.window = window.native(); // null: never initialized, so headless
    device.validation = config.gpu_validation;
    if (!s_state.device.init(device))
    {
        return false;
    }

    s_state.windowed = !s_state.device.headless();
    m_initialized = true; // So shutdown() releases whatever was created.

    bool ok = (!s_state.windowed || s_state.swapchain.init(s_state.device)) && s_state.frames.init(s_state.device);
    s_state.uploads.init(s_state.device);

    const CanvasSize size = drawing_size(s_state.display, { config.width, config.height });
    m_width = size.width;
    m_height = size.height;

    ok = ok && ensure_target(size, nullptr);
    ok = ok && (!s_state.windowed || create_present_pipeline(s_state.swapchain.format()));
    ok = ok && create_texture_storage(config);
    if (!ok)
    {
        shutdown();
        return false;
    }

    // The splash: drawn and presented once, and on screen until the first frame replaces it.
    const SplashImage& splash = config.splash != nullptr ? *config.splash : splash::kEmber;
    SplashTextures textures;
    if (upload_splash(splash, textures))
    {
        render_frame(nullptr, &textures, splash.background, nullptr, size);
    }
    else
    {
        log::warning(log::Channel::Renderer, "The splash could not be uploaded: not shown");
    }

    s_state.device.wait_idle();
    textures.indices.destroy(s_state.device);
    textures.palette.destroy(s_state.device);
    return true;
}

void Backend::shutdown()
{
    if (!m_initialized)
    {
        return;
    }

    vk::Device& device = s_state.device;
    device.wait_idle();

    s_state.readback.destroy(device);
    s_state.present.destroy(device);
    release_scene_pipelines(nullptr);
    for (StaticMesh& mesh : s_state.meshes)
    {
        mesh.vertices.destroy(device);
        mesh.indices.destroy(device);
    }
    s_state.meshes.shutdown();
    for (DisplacedSurface& surface : s_state.surfaces)
    {
        for (vk::Buffer& points : surface.points)
        {
            points.destroy(device);
        }
    }
    s_state.surfaces.shutdown();
    for (DisplacedLevel& level : s_state.levels)
    {
        level.indices.destroy(device);
        level.index_count = 0;
    }
    for (Texture& texture : s_state.textures)
    {
        texture.image.destroy(device);
    }
    for (Palette& palette : s_state.palettes)
    {
        palette.image.destroy(device);
    }
    s_state.textures.shutdown();
    s_state.palettes.shutdown();
    s_state.unused_rgba.destroy(device);
    s_state.unused_indices.destroy(device);
    s_state.depth.destroy(device);
    s_state.color.destroy(device);
    s_state.frames.shutdown(device);
    s_state.swapchain.shutdown(device);
    device.shutdown();

    s_state.windowed = false;
    s_state.depth_format = VK_FORMAT_UNDEFINED;
    s_state.present_format = VK_FORMAT_UNDEFINED;
    m_initialized = false;
}

bool Backend::set_display(const DisplayConfig& display)
{
    // Any mode can be drawn on PC: it changes the drawing size (PcResolution::Console) and the
    // depth format. The PS2's colour formats and interlacing do not apply.
    EMBER_ASSERT(m_initialized);

    s_state.pending_display = display;
    s_state.display_pending = true;
    return true;
}

void Backend::begin_frame()
{
    EMBER_ASSERT(m_initialized);

    if (s_state.display_pending)
    {
        s_state.display = s_state.pending_display;
        s_state.display_pending = false;
    }

    // The size the game draws at this frame; the target follows it in submit().
    const CanvasSize size = drawing_size(s_state.display, { m_width, m_height });
    m_width = size.width;
    m_height = size.height;
}

TextureStats Backend::texture_stats() const
{
    return {}; // no VRAM budget: textures live in the device's memory
}

bool Backend::capture_displayed(Image& out)
{
    EMBER_ASSERT(m_initialized);

    if (!s_state.color.valid() ||
        !ensure_readback(static_cast<VkDeviceSize>(s_state.color.width()) * s_state.color.height() * 4))
    {
        return false;
    }

    // Outside a frame: the target still holds what was last presented.
    s_state.device.wait_idle();
    const vk::ImageState state = s_state.color.state();

    const VkCommandBuffer command_buffer = s_state.device.begin_immediate();
    vk::record_image_to_buffer(command_buffer, s_state.color, s_state.readback);
    s_state.color.transition(command_buffer, state == vk::ImageState::Undefined ? vk::ImageState::ShaderRead : state);
    if (!s_state.device.end_immediate())
    {
        return false;
    }

    convert_capture(out);
    return out.valid();
}

void Backend::submit(const FrameData& frame, Image* capture)
{
    EMBER_ASSERT(m_initialized);
    EMBER_ASSERT(frame.vertices.size() <= kMaxCanvasVertices && frame.vertices.size() % 3 == 0);

    render_frame(&frame, nullptr, frame.clear_color, capture, { m_width, m_height });
}

// ---- Textures and palettes --------------------------------------------------------------------

bool Backend::create_texture(u32 index, const TextureDesc& desc)
{
    EMBER_ASSERT(m_initialized && index < s_state.textures.size() && !s_state.textures[index].live);

    Texture& texture = s_state.textures[index];
    texture.indexed = is_indexed(desc.format);
    texture.levels = 1;

    vk::ImageDesc image;
    image.width = desc.width;
    image.height = desc.height;
    image.format = texture.indexed ? VK_FORMAT_R8_UINT : VK_FORMAT_R8G8B8A8_UNORM;
    image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    // Outside a frame: the upload runs now, through its own staging buffer.
    if (!texture.image.create(s_state.device, image) || !upload_texels(texture, desc))
    {
        log::error(log::Channel::Renderer, "Texture %ux%u could not be created", static_cast<u32>(desc.width),
                   static_cast<u32>(desc.height));
        texture.image.destroy(s_state.device);
        return false;
    }
    texture.live = true;
    return true;
}

bool Backend::create_cooked_texture(u32 index, const CookedTextureDesc& desc)
{
    EMBER_ASSERT(m_initialized && index < s_state.textures.size() && !s_state.textures[index].live);

    Texture& texture = s_state.textures[index];
    texture.indexed = is_indexed(desc.format);
    texture.levels = static_cast<u32>(desc.levels.size());

    vk::ImageDesc image;
    image.width = desc.width;
    image.height = desc.height;
    image.format = texture.indexed ? VK_FORMAT_R8_UINT : VK_FORMAT_R8G8B8A8_UNORM;
    image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    image.levels = texture.levels;

    if (!texture.image.create(s_state.device, image) || !upload_cooked_texels(texture, desc))
    {
        log::error(log::Channel::Renderer, "Cooked texture %ux%u could not be created", static_cast<u32>(desc.width),
                   static_cast<u32>(desc.height));
        texture.image.destroy(s_state.device);
        return false;
    }
    texture.live = true;
    return true;
}

void Backend::update_texture(u32 index, const TextureDesc& desc)
{
    EMBER_ASSERT(m_initialized && index < s_state.textures.size() && s_state.textures[index].live);

    // Frames in flight may still draw the old texels: rare enough to wait for them.
    s_state.device.wait_idle();
    if (!upload_texels(s_state.textures[index], desc)) [[unlikely]]
    {
        log::error(log::Channel::Renderer, "Texture %ux%u could not be updated", static_cast<u32>(desc.width),
                   static_cast<u32>(desc.height));
    }
}

void Backend::destroy_texture(u32 index)
{
    EMBER_ASSERT(m_initialized && index < s_state.textures.size() && s_state.textures[index].live);

    // Frames in flight may still draw it: rare enough to wait for them.
    s_state.device.wait_idle();
    s_state.textures[index].image.destroy(s_state.device);
    s_state.textures[index].live = false;
}

bool Backend::create_static_mesh(u32 index, const StaticMeshDesc& desc)
{
    EMBER_ASSERT(m_initialized && index < s_state.meshes.size() && !s_state.meshes[index].live);

    StaticMesh& mesh = s_state.meshes[index];
    const VkDeviceSize vertex_bytes = desc.vertices.size_bytes();
    const VkDeviceSize index_bytes = desc.indices.size_bytes();
    const std::span<const u8> vertices{ static_cast<const u8*>(static_cast<const void*>(desc.vertices.data())),
                                        static_cast<usize>(vertex_bytes) };
    const std::span<const u8> indices{ static_cast<const u8*>(static_cast<const void*>(desc.indices.data())),
                                       static_cast<usize>(index_bytes) };

    // Outside a frame: the uploads run now, through their own staging buffers.
    const bool ok = mesh.vertices.create(s_state.device, vertex_bytes,
                                         VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                         vk::MemoryUsage::Gpu) &&
                    mesh.indices.create(s_state.device, index_bytes,
                                        VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                        vk::MemoryUsage::Gpu) &&
                    s_state.uploads.upload_buffer(mesh.vertices, 0, vertices) &&
                    s_state.uploads.upload_buffer(mesh.indices, 0, indices);
    if (!ok)
    {
        log::error(log::Channel::Renderer, "Static mesh of %zu vertices could not be created", desc.vertices.size());
        mesh.vertices.destroy(s_state.device);
        mesh.indices.destroy(s_state.device);
        return false;
    }

    mesh.index_count = static_cast<u32>(desc.indices.size());
    mesh.live = true;
    return true;
}

void Backend::destroy_static_mesh(u32 index)
{
    EMBER_ASSERT(m_initialized && index < s_state.meshes.size() && s_state.meshes[index].live);

    // Frames in flight may still draw it: rare enough to wait for them.
    s_state.device.wait_idle();
    StaticMesh& mesh = s_state.meshes[index];
    mesh.vertices.destroy(s_state.device);
    mesh.indices.destroy(s_state.device);
    mesh.live = false;
}

bool Backend::create_displaced_surface(u32 index, const DisplacedSurfaceDesc& desc)
{
    EMBER_ASSERT(m_initialized && index < s_state.surfaces.size() && !s_state.surfaces[index].live);

    // Each level's points from the image's patches into grid order (a patch's edge points are its
    // neighbours' too: either copy, they are the same).
    DisplacedSurface& surface = s_state.surfaces[index];
    bool ok = true;
    for (u32 level = 0; level < kDisplacementLevels && ok; ++level)
    {
        const u32 quads = 1u << level;
        const u32 points = kDisplacementPatches * quads + 1;
        Array<DisplacementPoint> grid;
        ok = grid.init(points * points, mem::Tag::Renderer);
        for (u32 j = 0; j < points && ok; ++j)
        {
            for (u32 i = 0; i < points; ++i)
            {
                grid.push_back(displacement_point_at(*desc.image, quads, i, j));
            }
        }

        const std::span<const u8> bytes{ static_cast<const u8*>(static_cast<const void*>(grid.data())),
                                         grid.size() * sizeof(DisplacementPoint) };
        ok = ok &&
             surface.points[level].create(s_state.device, bytes.size(),
                                          VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                          vk::MemoryUsage::Gpu) &&
             s_state.uploads.upload_buffer(surface.points[level], 0, bytes);
    }
    if (!ok)
    {
        log::error(log::Channel::Renderer, "Displaced surface of %s could not be created", desc.image->name);
        for (vk::Buffer& points : surface.points)
        {
            points.destroy(s_state.device);
        }
        return false;
    }

    surface.desc = desc;
    surface.live = true;
    return true;
}

void Backend::destroy_displaced_surface(u32 index)
{
    EMBER_ASSERT(m_initialized && index < s_state.surfaces.size() && s_state.surfaces[index].live);

    // Frames in flight may still draw it: rare enough to wait for them.
    s_state.device.wait_idle();
    DisplacedSurface& surface = s_state.surfaces[index];
    for (vk::Buffer& points : surface.points)
    {
        points.destroy(s_state.device);
    }
    surface.live = false;
}

void Backend::create_palette(u32 index)
{
    EMBER_ASSERT(m_initialized && index < s_state.palettes.size() && !s_state.palettes[index].live);

    Palette& palette = s_state.palettes[index];
    vk::ImageDesc image;
    image.width = kPaletteColors;
    image.height = 1;
    image.format = VK_FORMAT_R8G8B8A8_UNORM;
    image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    const bool created = palette.image.create(s_state.device, image);
    EMBER_VERIFY_MSG(created, "palette image %u", index);

    std::memset(palette.colors, 0, sizeof(palette.colors));
    palette.live = true;
    palette.dirty = true;
}

void Backend::update_palette(u32 index, std::span<const PaletteColor, kPaletteColors> colors)
{
    EMBER_ASSERT(m_initialized && index < s_state.palettes.size() && s_state.palettes[index].live);

    Palette& palette = s_state.palettes[index];
    for (u32 i = 0; i < kPaletteColors; ++i)
    {
        const PaletteColor& c = colors[i];
        palette.colors[i] = static_cast<u32>(c.r) | static_cast<u32>(c.g) << 8 | static_cast<u32>(c.b) << 16 |
                            static_cast<u32>(c.a) << 24;
    }
    palette.dirty = true;
}

void Backend::update_palette_clut(u32 index, std::span<const u32, kPaletteColors> clut)
{
    EMBER_ASSERT(m_initialized && index < s_state.palettes.size() && s_state.palettes[index].live);

    // The PC's palettes are in index order: CSM1 undone.
    Palette& palette = s_state.palettes[index];
    for (u32 i = 0; i < kPaletteColors; ++i)
    {
        palette.colors[i] = clut[vk::csm1_index(i)];
    }
    palette.dirty = true;
}

void Backend::destroy_palette(u32 index)
{
    EMBER_ASSERT(m_initialized && index < s_state.palettes.size() && s_state.palettes[index].live);

    s_state.device.wait_idle();
    s_state.palettes[index].image.destroy(s_state.device);
    s_state.palettes[index].live = false;
    s_state.palettes[index].dirty = false;
}

} // namespace ember::renderer
