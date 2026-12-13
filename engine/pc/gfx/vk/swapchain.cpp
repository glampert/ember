// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: swapchain.cpp
// Brief: Swapchain creation, recreation on resize, acquire and present.
// ================================================================================================

#include "ember/engine/pc/gfx/vk/swapchain.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/pc/gfx/vk/check.hpp"
#include "ember/engine/pc/gfx/vk/device.hpp"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

namespace ember::gfx::vk
{
namespace
{

// The window's size in pixels (larger than its size in points on a high-DPI display).
VkExtent2D framebuffer_extent(const Device& device)
{
    int width = 0;
    int height = 0;
    glfwGetFramebufferSize(device.window(), &width, &height);
    return { static_cast<u32>(width > 0 ? width : 0), static_cast<u32>(height > 0 ? height : 0) };
}

} // namespace

Swapchain::~Swapchain()
{
    EMBER_ASSERT_MSG(m_swapchain == VK_NULL_HANDLE, "vk::Swapchain destroyed without shutdown()");
}

bool Swapchain::init(Device& device)
{
    EMBER_ASSERT(!device.headless());

    // UNORM, not sRGB: colours go out as written, as they do to the TV on PS2.
    VkSurfaceFormatKHR formats[64];
    u32 format_count = 64;
    vkGetPhysicalDeviceSurfaceFormatsKHR(device.physical_device(), device.surface(), &format_count, formats);
    if (format_count == 0)
    {
        log::error(log::Channel::Renderer, "The window surface reports no formats");
        return false;
    }

    m_format = formats[0];
    for (u32 i = 0; i < format_count; ++i)
    {
        const VkFormat format = formats[i].format;
        if ((format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_R8G8B8A8_UNORM) &&
            formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        {
            m_format = formats[i];
            break;
        }
    }

    // A minimised window has no size yet: the first acquire with one creates the swapchain.
    const VkExtent2D extent = framebuffer_extent(device);
    return extent.width == 0 || extent.height == 0 || create(device, extent);
}

void Swapchain::shutdown(Device& device)
{
    destroy(device);
}

bool Swapchain::create(Device& device, VkExtent2D extent)
{
    VkSurfaceCapabilitiesKHR capabilities;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device.physical_device(), device.surface(), &capabilities);

    // The surface's own size when it has one; the window's otherwise, within the surface's limits.
    if (capabilities.currentExtent.width != 0xFFFFFFFFu)
    {
        extent = capabilities.currentExtent;
    }
    extent.width = extent.width < capabilities.minImageExtent.width ? capabilities.minImageExtent.width : extent.width;
    extent.width = extent.width > capabilities.maxImageExtent.width ? capabilities.maxImageExtent.width : extent.width;
    extent.height =
        extent.height < capabilities.minImageExtent.height ? capabilities.minImageExtent.height : extent.height;
    extent.height =
        extent.height > capabilities.maxImageExtent.height ? capabilities.maxImageExtent.height : extent.height;
    if (extent.width == 0 || extent.height == 0)
    {
        return false;
    }

    u32 image_count = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount != 0 && image_count > capabilities.maxImageCount)
    {
        image_count = capabilities.maxImageCount;
    }

    VkSwapchainCreateInfoKHR info = {};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = device.surface();
    info.minImageCount = image_count;
    info.imageFormat = m_format.format;
    info.imageColorSpace = m_format.colorSpace;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = capabilities.currentTransform;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR; // Always available; paces frames to the display.
    info.clipped = VK_TRUE;

    const VkDevice handle = device.handle();
    if (!check(vkCreateSwapchainKHR(handle, &info, nullptr, &m_swapchain), "vkCreateSwapchainKHR"))
    {
        m_swapchain = VK_NULL_HANDLE;
        return false;
    }

    m_extent = extent;
    m_image_count = kMaxSwapchainImages;
    const VkResult listed = vkGetSwapchainImagesKHR(handle, m_swapchain, &m_image_count, m_images);
    EMBER_VERIFY_MSG(listed == VK_SUCCESS, "more than %u swapchain images", kMaxSwapchainImages);

    for (u32 i = 0; i < m_image_count; ++i)
    {
        VkImageViewCreateInfo view = {};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = m_images[i];
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = m_format.format;
        view.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        check(vkCreateImageView(handle, &view, nullptr, &m_views[i]), "vkCreateImageView (swapchain)");

        VkSemaphoreCreateInfo semaphore = {};
        semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        check(vkCreateSemaphore(handle, &semaphore, nullptr, &m_render_finished[i]), "vkCreateSemaphore");
    }

    m_out_of_date = false;
    return true;
}

void Swapchain::destroy(Device& device)
{
    if (m_swapchain == VK_NULL_HANDLE)
    {
        return;
    }

    const VkDevice handle = device.handle();
    vkDeviceWaitIdle(handle);

    for (u32 i = 0; i < m_image_count; ++i)
    {
        vkDestroySemaphore(handle, m_render_finished[i], nullptr);
        vkDestroyImageView(handle, m_views[i], nullptr);
        m_render_finished[i] = VK_NULL_HANDLE;
        m_views[i] = VK_NULL_HANDLE;
        m_images[i] = VK_NULL_HANDLE;
    }

    vkDestroySwapchainKHR(handle, m_swapchain, nullptr);
    m_swapchain = VK_NULL_HANDLE;
    m_image_count = 0;
    m_extent = {};
}

bool Swapchain::acquire(Device& device, VkSemaphore image_available, u32* image_index)
{
    const VkExtent2D wanted = framebuffer_extent(device);
    if (wanted.width == 0 || wanted.height == 0)
    {
        return false; // Minimised.
    }

    if (m_swapchain == VK_NULL_HANDLE || m_out_of_date || wanted.width != m_extent.width ||
        wanted.height != m_extent.height)
    {
        destroy(device);
        if (!create(device, wanted))
        {
            return false;
        }
    }

    VkResult acquired =
        vkAcquireNextImageKHR(device.handle(), m_swapchain, UINT64_MAX, image_available, VK_NULL_HANDLE, image_index);
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR)
    {
        // The semaphore was not signalled: it can be used again on the new swapchain.
        destroy(device);
        if (!create(device, wanted))
        {
            return false;
        }
        acquired = vkAcquireNextImageKHR(device.handle(), m_swapchain, UINT64_MAX, image_available, VK_NULL_HANDLE,
                                         image_index);
    }

    if (acquired == VK_SUBOPTIMAL_KHR)
    {
        m_out_of_date = true; // Still usable this frame; recreated at the next acquire.
        return true;
    }
    return check(acquired, "vkAcquireNextImageKHR");
}

void Swapchain::present(Device& device, u32 image_index)
{
    VkPresentInfoKHR present = {};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &m_render_finished[image_index];
    present.swapchainCount = 1;
    present.pSwapchains = &m_swapchain;
    present.pImageIndices = &image_index;

    const VkResult presented = vkQueuePresentKHR(device.queue(), &present);
    if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR)
    {
        m_out_of_date = true;
    }
    else
    {
        check(presented, "vkQueuePresentKHR");
    }
}

} // namespace ember::gfx::vk
