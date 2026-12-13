// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: swapchain.hpp
// Brief: The window's swapchain: FIFO (paced by the display), UNORM colour (the picture goes out
//        as written, as it does to a TV), recreated when the window's pixel size changes or the
//        surface reports it out of date. The renderer draws into its own target and only copies
//        that in at present (D-57), so the images need nothing beyond COLOR_ATTACHMENT.
// ================================================================================================
#pragma once

#include "ember/engine/pc/gfx/vk/vulkan.hpp"
#include "ember/engine/types.hpp"

namespace ember::gfx::vk
{

class Device;

constexpr u32 kMaxSwapchainImages = 8;

class Swapchain final
{
public:
    Swapchain() = default;
    Swapchain(const Swapchain&) = delete;
    Swapchain& operator=(const Swapchain&) = delete;
    ~Swapchain(); // asserts shutdown() ran

    bool init(Device& device);
    void shutdown(Device& device);

    // Acquires the next image, signalling `image_available` when it is ready. Recreates the
    // swapchain first when the window's size changed. False when there is nothing to present to
    // (a minimised window) or the swapchain could not be made: skip presenting this frame.
    bool acquire(Device& device, VkSemaphore image_available, u32* image_index);

    // Presents an acquired image once `render_finished(image_index)` signals.
    void present(Device& device, u32 image_index);

    // Signalled by the frame that draws into the image, waited for by its present. One per
    // image: an image's semaphore is reused only after that image's present.
    VkSemaphore render_finished(u32 image_index) const { return m_render_finished[image_index]; }

    VkImage image(u32 image_index) const { return m_images[image_index]; }
    VkImageView view(u32 image_index) const { return m_views[image_index]; }
    VkFormat format() const { return m_format.format; }
    VkExtent2D extent() const { return m_extent; }

private:
    bool create(Device& device, VkExtent2D extent);
    void destroy(Device& device);

    VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
    VkSurfaceFormatKHR m_format = {};
    VkExtent2D m_extent = {};
    u32 m_image_count = 0;
    VkImage m_images[kMaxSwapchainImages] = {};
    VkImageView m_views[kMaxSwapchainImages] = {};
    VkSemaphore m_render_finished[kMaxSwapchainImages] = {};
    bool m_out_of_date = false;
};

} // namespace ember::gfx::vk
