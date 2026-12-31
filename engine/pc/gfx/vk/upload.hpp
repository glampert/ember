// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: upload.hpp
// Brief: CPU data into GPU images and buffers. Inside a frame (between begin_frame and the
//        frame's rendering) the data is staged in the frame's upload buffer and the copies are
//        recorded into its command buffer, so they run before its draws. Outside a frame, or when
//        the frame's upload budget is spent, the data goes through a staging buffer of its own and
//        the device's immediate command buffer, and the call returns once the copy is done.
// ================================================================================================
#pragma once

#include "ember/engine/pc/gfx/vk/image.hpp"
#include "ember/engine/pc/gfx/vk/vulkan.hpp"

#include <span>

namespace ember::gfx::vk
{

class Buffer;
class Device;
class FrameContext;

class UploadQueue final
{
public:
    void init(Device& device) { m_device = &device; }

    // Between these, uploads are recorded into `frame`. Call before the frame starts rendering:
    // copies cannot be recorded inside a render pass.
    void begin_frame(FrameContext& frame) { m_frame = &frame; }
    void end_frame() { m_frame = nullptr; }

    // The whole image, every mip level: `texels` holds each level's width * height *
    // format_texel_bytes bytes, level 0 first, rows packed. The image ends in `after`.
    bool upload_image(Image& image, std::span<const u8> texels, ImageState after = ImageState::ShaderRead);

    // `bytes` into `buffer` at `offset`; the buffer is then readable by vertex input and shaders.
    bool upload_buffer(Buffer& buffer, VkDeviceSize offset, std::span<const u8> bytes);

private:
    Device* m_device = nullptr;
    FrameContext* m_frame = nullptr;
};

} // namespace ember::gfx::vk
