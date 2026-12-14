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
//   frame start ── canvas (or the splash) into the target ── [capture copy]
//               ── acquire ── present pass: target into the fitted rectangle ── submit, present
//
// Without a window (a sys::Window never initialized) the backend is headless: it draws and
// captures, and presents nothing. The unit tests run it that way.
// ================================================================================================

#include "ember/engine/renderer/backend.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/pc/gfx/vk/buffer.hpp"
#include "ember/engine/pc/gfx/vk/device.hpp"
#include "ember/engine/pc/gfx/vk/fit.hpp"
#include "ember/engine/pc/gfx/vk/frame.hpp"
#include "ember/engine/pc/gfx/vk/image.hpp"
#include "ember/engine/pc/gfx/vk/pipeline.hpp"
#include "ember/engine/pc/gfx/vk/pixels.hpp"
#include "ember/engine/pc/gfx/vk/swapchain.hpp"
#include "ember/engine/pc/gfx/vk/upload.hpp"
#include "ember/engine/renderer/display.hpp"
#include "ember/engine/renderer/splash.hpp"
#include "ember/engine/sys/thread.hpp"
#include "ember/engine/sys/window.hpp"

#include "splash/ember.splash.hpp"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <cstddef>
#include <cstring>

namespace ember::renderer
{
namespace
{

namespace vk = gfx::vk;

// ---- Built-in Shaders -------------------------------------------------------------------------

constexpr u32 kCanvasVertexShader[] = {
#include "shaders/canvas.vert.spv.inc"
};
constexpr u32 kCanvasFragmentShader[] = {
#include "shaders/canvas.frag.spv.inc"
};
constexpr u32 kSplashVertexShader[] = {
#include "shaders/splash.vert.spv.inc"
};
constexpr u32 kSplashFragmentShader[] = {
#include "shaders/splash.frag.spv.inc"
};
constexpr u32 kPresentVertexShader[] = {
#include "shaders/present.vert.spv.inc"
};
constexpr u32 kPresentFragmentShader[] = {
#include "shaders/present.frag.spv.inc"
};

// ---- Constants / Uniform buffers --------------------------------------------------------------

// The target's colour: RGBA8, so a capture is a byte copy (alpha dropped).
constexpr VkFormat kTargetFormat = VK_FORMAT_R8G8B8A8_UNORM;

// The splash's scale is whole multiples of this canvas (1 at the PS2's size).
constexpr u32 kSplashReferenceWidth = 640;
constexpr u32 kSplashReferenceHeight = 448;

// A minimised window has nothing to present to: the loop sleeps this long a frame instead.
constexpr u32 kMinimisedSleepUs = 16'000;

struct CanvasConstants
{
    f32 pixel_to_ndc[2];
};

struct SplashConstants
{
    f32 rect[4]; // x, y, width, height in target pixels
    f32 pixel_to_ndc[2];
    f32 image_size[2];
};

// ---- Backend State ----------------------------------------------------------------------------

struct State
{
    vk::Device device;
    vk::Swapchain swapchain;
    vk::Frames frames;
    vk::UploadQueue uploads;
    bool windowed = false;

    // The render target, and the depth format it and the scene pipelines were made for.
    vk::Image color;
    vk::Image depth;
    VkFormat depth_format = VK_FORMAT_UNDEFINED;

    vk::Pipeline canvas;  // into the target
    vk::Pipeline splash;  // into the target
    vk::Pipeline present; // into the swapchain
    VkFormat present_format = VK_FORMAT_UNDEFINED;

    vk::Buffer readback; // captures

    Config config;
    DisplayConfig display;
    DisplayConfig pending_display;
    bool display_pending = false;
};

static State s_state;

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

// D16 or D32, as asked; the other if the device cannot attach that one.
VkFormat choose_depth_format(DepthFormat depth)
{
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

    const vk::DescriptorBinding splash_bindings[] = {
        { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT }, // indices
        { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT }, // palette
    };

    vk::PipelineDesc splash;
    splash.name = "splash";
    splash.vertex_shader = kSplashVertexShader;
    splash.fragment_shader = kSplashFragmentShader;
    splash.color_format = kTargetFormat;
    splash.depth_format = depth_format;
    splash.push_constant_bytes = sizeof(SplashConstants);
    splash.bindings = splash_bindings;

    return s_state.canvas.create(s_state.device, canvas) && s_state.splash.create(s_state.device, splash);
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
        s_state.depth_format == depth_format)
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

    if (depth_format != s_state.depth_format)
    {
        if (retired != nullptr)
        {
            s_state.canvas.retire(*retired);
            s_state.splash.retire(*retired);
        }
        else
        {
            s_state.canvas.destroy(s_state.device);
            s_state.splash.destroy(s_state.device);
        }

        s_state.depth_format = depth_format;
        if (!create_scene_pipelines(depth_format))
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

    if (!s_state.color.create(s_state.device, color) || !s_state.depth.create(s_state.device, depth))
    {
        log::error(log::Channel::Renderer, "Render target %ux%u could not be created", static_cast<u32>(size.width),
                   static_cast<u32>(size.height));
        return false;
    }

    log::info(log::Channel::Renderer, "Drawing at %ux%u, depth %s", static_cast<u32>(size.width),
              static_cast<u32>(size.height), depth_format == VK_FORMAT_D32_SFLOAT ? "D32" : "D16");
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
    s_state.depth.transition(command_buffer, vk::ImageState::DepthAttachment);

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
    rendering.pDepthAttachment = &depth;

    vkCmdBeginRenderingKHR(command_buffer, &rendering);
    set_viewport(command_buffer, 0, 0, s_state.color.width(), s_state.color.height());
}

void record_canvas(vk::FrameContext& frame, const FrameData& data)
{
    if (data.vertex_count == 0)
    {
        return;
    }

    const VkDeviceSize bytes = static_cast<VkDeviceSize>(data.vertex_count) * sizeof(CanvasVertex);
    const vk::UploadSpan vertices = frame.allocate(bytes, 16);
    if (!vertices.valid())
    {
        log::warning(log::Channel::Renderer, "Frame upload buffer full: canvas dropped");
        return;
    }
    std::memcpy(vertices.bytes.data(), data.vertices, static_cast<usize>(bytes));

    CanvasConstants constants;
    constants.pixel_to_ndc[0] = 2.0f / static_cast<f32>(s_state.color.width());
    constants.pixel_to_ndc[1] = 2.0f / static_cast<f32>(s_state.color.height());

    const VkCommandBuffer command_buffer = frame.command_buffer();
    vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s_state.canvas.handle());
    vkCmdPushConstants(command_buffer, s_state.canvas.layout(), VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(constants),
                       &constants);
    vkCmdBindVertexBuffers(command_buffer, 0, 1, &vertices.buffer, &vertices.offset);
    vkCmdDraw(command_buffer, data.vertex_count, 1, 0, 0);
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

// The splash's images, uploaded at init and released once it has been drawn.
struct SplashTextures
{
    vk::Image indices; // R8_UINT, kSplashWidth x kSplashHeight
    vk::Image palette; // RGBA8, 256 x 1, linear order
};

bool upload_splash(const SplashImage& splash, SplashTextures& textures)
{
    vk::ImageDesc indices;
    indices.width = kSplashWidth;
    indices.height = kSplashHeight;
    indices.format = VK_FORMAT_R8_UINT;
    indices.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    vk::ImageDesc palette;
    palette.width = 256;
    palette.height = 1;
    palette.format = VK_FORMAT_R8G8B8A8_UNORM;
    palette.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    if (!textures.indices.create(s_state.device, indices) || !textures.palette.create(s_state.device, palette))
    {
        return false;
    }

    // The GS CLUT is in CSM1 order with alpha 0x80: linear order and UNORM alpha for the shader.
    u32 colours[256];
    vk::gs_palette_to_rgba8({ splash.palette, 256 }, colours);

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

    SplashConstants constants;
    constants.rect[0] = static_cast<f32>((static_cast<s32>(width) - splash_width) / 2);
    constants.rect[1] = static_cast<f32>((static_cast<s32>(height) - splash_height) / 2);
    constants.rect[2] = static_cast<f32>(splash_width);
    constants.rect[3] = static_cast<f32>(splash_height);
    constants.pixel_to_ndc[0] = 2.0f / static_cast<f32>(width);
    constants.pixel_to_ndc[1] = 2.0f / static_cast<f32>(height);
    constants.image_size[0] = static_cast<f32>(kSplashWidth);
    constants.image_size[1] = static_cast<f32>(kSplashHeight);

    const VkDescriptorSet set = frame.allocate_set(s_state.device, s_state.splash.set_layout());
    write_image_descriptor(set, 0, textures.indices, s_state.device.nearest_sampler());
    write_image_descriptor(set, 1, textures.palette, s_state.device.nearest_sampler());

    const VkCommandBuffer command_buffer = frame.command_buffer();
    vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s_state.splash.handle());
    vkCmdBindDescriptorSets(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, s_state.splash.layout(), 0, 1, &set, 0,
                            nullptr);
    vkCmdPushConstants(command_buffer, s_state.splash.layout(), VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(constants),
                       &constants);
    vkCmdDraw(command_buffer, 6, 1, 0, 0);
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

    const bool target_ready = ensure_target(size, &frame.deletions());
    if (target_ready)
    {
        begin_scene(command_buffer, clear);
        if (data != nullptr)
        {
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
    s_state.splash.destroy(device);
    s_state.canvas.destroy(device);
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
    EMBER_ASSERT(frame.vertex_count <= kMaxCanvasVertices && frame.vertex_count % 3 == 0);

    render_frame(&frame, nullptr, frame.clear_color, capture, { m_width, m_height });
}

} // namespace ember::renderer
