// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: context.cpp
// Brief: Vulkan instance, device, swapchain and frames in flight for the PC renderer backend.
// ================================================================================================

#include "ember/engine/pc/gfx/vk/context.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/pc/gfx/vk/vulkan_loader.hpp"
#include "ember/engine/sys/window.hpp"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <cstring>

namespace ember::gfx::vk
{
namespace
{

constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";
constexpr const char* kPortabilitySubset = "VK_KHR_portability_subset";
constexpr u32 kMaxNames = 32;
constexpr u32 kMaxEnumerated = 256;

static u32 s_validation_messages = 0;

VKAPI_ATTR VkBool32 VKAPI_CALL on_validation_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                     VkDebugUtilsMessageTypeFlagsEXT /*types*/,
                                                     const VkDebugUtilsMessengerCallbackDataEXT* data, void* /*user*/)
{
    ++s_validation_messages;

    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
    {
        log::error(log::Channel::Renderer, "Vulkan: %s", data->pMessage);
    }
    else
    {
        log::warning(log::Channel::Renderer, "Vulkan: %s", data->pMessage);
    }

    return VK_FALSE;
}

bool has_instance_layer(const char* name)
{
    VkLayerProperties layers[kMaxEnumerated];
    u32 count = kMaxEnumerated;
    vkEnumerateInstanceLayerProperties(&count, layers);

    for (u32 i = 0; i < count; ++i)
    {
        if (std::strcmp(layers[i].layerName, name) == 0)
        {
            return true;
        }
    }
    return false;
}

bool has_instance_extension(const char* name)
{
    VkExtensionProperties extensions[kMaxEnumerated];
    u32 count = kMaxEnumerated;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, extensions);

    for (u32 i = 0; i < count; ++i)
    {
        if (std::strcmp(extensions[i].extensionName, name) == 0)
        {
            return true;
        }
    }
    return false;
}

bool has_device_extension(VkPhysicalDevice device, const char* name)
{
    VkExtensionProperties extensions[kMaxEnumerated];
    u32 count = kMaxEnumerated;
    vkEnumerateDeviceExtensionProperties(device, nullptr, &count, extensions);

    for (u32 i = 0; i < count; ++i)
    {
        if (std::strcmp(extensions[i].extensionName, name) == 0)
        {
            return true;
        }
    }
    return false;
}

void add_name(const char** names, u32* count, const char* name)
{
    EMBER_VERIFY(*count < kMaxNames);
    names[(*count)++] = name;
}

} // namespace

// ---- Init and shutdown ------------------------------------------------------------------------

bool Context::init(sys::Window& window, bool enable_validation)
{
    m_window = &window;

    if (!load_vulkan_loader())
    {
        return false;
    }

    if (!create_instance(enable_validation) || !pick_device() || !create_device())
    {
        return false;
    }

    if (!create_swapchain() || !create_frames())
    {
        return false;
    }

    return true;
}

void Context::shutdown()
{
    if (m_device != VK_NULL_HANDLE)
    {
        vkDeviceWaitIdle(m_device);

        for (u32 i = 0; i < kFramesInFlight; ++i)
        {
            vkDestroyFence(m_device, m_in_flight[i], nullptr);
            vkDestroySemaphore(m_device, m_image_available[i], nullptr);
        }
        vkDestroyCommandPool(m_device, m_command_pool, nullptr);

        destroy_readback();
        destroy_swapchain();
        vkDestroyDevice(m_device, nullptr);
        m_device = VK_NULL_HANDLE;
    }

    if (m_instance != VK_NULL_HANDLE)
    {
        vkDestroySurfaceKHR(m_instance, m_surface, nullptr);

        if (m_messenger != VK_NULL_HANDLE)
        {
            vkDestroyDebugUtilsMessengerEXT(m_instance, m_messenger, nullptr);
            log::info(log::Channel::Renderer, "Vulkan validation: %u messages", s_validation_messages);
        }

        vkDestroyInstance(m_instance, nullptr);
        m_instance = VK_NULL_HANDLE;
    }
}

bool Context::create_instance(bool enable_validation)
{
    const char* extensions[kMaxNames];
    u32 extension_count = 0;

    u32 glfw_count = 0;
    const char** glfw_extensions = glfwGetRequiredInstanceExtensions(&glfw_count);
    if (glfw_extensions == nullptr)
    {
        log::error(log::Channel::Renderer, "glfw found no Vulkan surface support");
        return false;
    }

    for (u32 i = 0; i < glfw_count; ++i)
    {
        add_name(extensions, &extension_count, glfw_extensions[i]);
    }

    // MoltenVK is a portability implementation: it is enumerated only when asked for.
    VkInstanceCreateFlags flags = 0;
    if (has_instance_extension(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME))
    {
        add_name(extensions, &extension_count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
        flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
    }

    const char* layers[1];
    u32 layer_count = 0;
    bool debug_utils = false;
    if (enable_validation)
    {
        if (has_instance_layer(kValidationLayer) && has_instance_extension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME))
        {
            layers[layer_count++] = kValidationLayer;
            add_name(extensions, &extension_count, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            debug_utils = true;
        }
        else
        {
            log::info(log::Channel::Renderer, "Vulkan validation layers not installed: running without them");
        }
    }

    VkApplicationInfo app = {};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "Ember";
    app.pEngineName = "Ember";
    app.apiVersion = VK_API_VERSION_1_2;

    VkInstanceCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.flags = flags;
    info.pApplicationInfo = &app;
    info.enabledLayerCount = layer_count;
    info.ppEnabledLayerNames = layers;
    info.enabledExtensionCount = extension_count;
    info.ppEnabledExtensionNames = extensions;

    VkResult result = vkCreateInstance(&info, nullptr, &m_instance);

    // The layer is listed but its library did not load. Homebrew's manifest names the library
    // without a path, which macOS only finds through DYLD_FALLBACK_LIBRARY_PATH.
    if (result == VK_ERROR_LAYER_NOT_PRESENT && layer_count > 0)
    {
        log::warning(log::Channel::Renderer,
                     "Vulkan validation layer failed to load; running without it (macOS + Homebrew: "
                     "export DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib)");

        info.enabledLayerCount = 0;
        debug_utils = false;
        result = vkCreateInstance(&info, nullptr, &m_instance);
    }

    if (result != VK_SUCCESS)
    {
        log::error(log::Channel::Renderer, "vkCreateInstance failed: %d", static_cast<int>(result));
        return false;
    }
    volkLoadInstance(m_instance);

    if (debug_utils)
    {
        VkDebugUtilsMessengerCreateInfoEXT messenger = {};
        messenger.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        messenger.messageSeverity =
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        messenger.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        messenger.pfnUserCallback = &on_validation_message;
        vkCreateDebugUtilsMessengerEXT(m_instance, &messenger, nullptr, &m_messenger);
        log::info(log::Channel::Renderer, "Vulkan validation layers enabled");
    }

    if (glfwCreateWindowSurface(m_instance, m_window->native(), nullptr, &m_surface) != VK_SUCCESS)
    {
        log::error(log::Channel::Renderer, "glfwCreateWindowSurface failed");
        return false;
    }

    return true;
}

bool Context::pick_device()
{
    VkPhysicalDevice devices[16];
    u32 count = 16;
    vkEnumeratePhysicalDevices(m_instance, &count, devices);

    bool found = false;
    for (u32 i = 0; i < count; ++i)
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(devices[i], &properties);

        if (properties.apiVersion < VK_API_VERSION_1_2 ||
            !has_device_extension(devices[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME) ||
            !has_device_extension(devices[i], VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME))
        {
            continue;
        }

        VkQueueFamilyProperties families[16];
        u32 family_count = 16;
        vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &family_count, families);

        for (u32 family = 0; family < family_count; ++family)
        {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(devices[i], family, m_surface, &present);

            if ((families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0 && present == VK_TRUE)
            {
                // Take the first suitable device, but prefer a discrete GPU.
                if (!found || properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
                {
                    m_physical_device = devices[i];
                    m_queue_family = family;
                    found = true;
                }
                break;
            }
        }
    }

    if (!found)
    {
        log::error(log::Channel::Renderer, "No Vulkan 1.2 device with dynamic rendering and presentation");
        return false;
    }

    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(m_physical_device, &properties);
    log::info(log::Channel::Renderer, "Vulkan device: %s (API %u.%u.%u)", properties.deviceName,
              VK_API_VERSION_MAJOR(properties.apiVersion), VK_API_VERSION_MINOR(properties.apiVersion),
              VK_API_VERSION_PATCH(properties.apiVersion));

    m_portability_subset = has_device_extension(m_physical_device, kPortabilitySubset);
    return true;
}

bool Context::create_device()
{
    const f32 priority = 1.0f;

    VkDeviceQueueCreateInfo queue = {};
    queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue.queueFamilyIndex = m_queue_family;
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;

    const char* extensions[kMaxNames];
    u32 extension_count = 0;
    add_name(extensions, &extension_count, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    add_name(extensions, &extension_count, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
    if (m_portability_subset)
    {
        add_name(extensions, &extension_count, kPortabilitySubset); // Required when present.
    }

    VkPhysicalDeviceDynamicRenderingFeaturesKHR dynamic_rendering = {};
    dynamic_rendering.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES_KHR;
    dynamic_rendering.dynamicRendering = VK_TRUE;

    VkDeviceCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    info.pNext = &dynamic_rendering;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queue;
    info.enabledExtensionCount = extension_count;
    info.ppEnabledExtensionNames = extensions;

    const VkResult result = vkCreateDevice(m_physical_device, &info, nullptr, &m_device);
    if (result != VK_SUCCESS)
    {
        log::error(log::Channel::Renderer, "vkCreateDevice failed: %d", static_cast<int>(result));
        return false;
    }

    volkLoadDevice(m_device);
    vkGetDeviceQueue(m_device, m_queue_family, 0, &m_queue);
    return true;
}

// ---- Swapchain --------------------------------------------------------------------------------

bool Context::create_swapchain()
{
    VkSurfaceCapabilitiesKHR capabilities;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physical_device, m_surface, &capabilities);

    // UNORM, not sRGB: colours go out as written, as they do to the TV on PS2.
    VkSurfaceFormatKHR formats[64];
    u32 format_count = 64;
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_physical_device, m_surface, &format_count, formats);
    EMBER_VERIFY_MSG(format_count > 0, "the surface reports no formats");

    m_format = formats[0];
    for (u32 i = 0; i < format_count; ++i)
    {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM && formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        {
            m_format = formats[i];
            break;
        }
    }

    // On a high-DPI display the surface is larger than the window (pixels, not points).
    m_extent = capabilities.currentExtent;
    if (m_extent.width == 0xFFFFFFFFu)
    {
        int width = 0;
        int height = 0;
        glfwGetFramebufferSize(m_window->native(), &width, &height);
        m_extent.width = static_cast<u32>(width);
        m_extent.height = static_cast<u32>(height);
    }

    u32 image_count = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount != 0 && image_count > capabilities.maxImageCount)
    {
        image_count = capabilities.maxImageCount;
    }

    VkSwapchainCreateInfoKHR info = {};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = m_surface;
    info.minImageCount = image_count;
    info.imageFormat = m_format.format;
    info.imageColorSpace = m_format.colorSpace;
    info.imageExtent = m_extent;
    info.imageArrayLayers = 1;
    // Captures copy out of the image where the surface allows it.
    m_can_capture = (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (m_can_capture ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0u);
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = capabilities.currentTransform;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR; // Always available; paces frames to the display.
    info.clipped = VK_TRUE;

    VkResult result = vkCreateSwapchainKHR(m_device, &info, nullptr, &m_swapchain);
    if (result != VK_SUCCESS)
    {
        log::error(log::Channel::Renderer, "vkCreateSwapchainKHR failed: %d", static_cast<int>(result));
        return false;
    }

    m_image_count = kMaxSwapchainImages;
    result = vkGetSwapchainImagesKHR(m_device, m_swapchain, &m_image_count, m_images);
    EMBER_VERIFY_MSG(result == VK_SUCCESS, "more than %u swapchain images", kMaxSwapchainImages);

    for (u32 i = 0; i < m_image_count; ++i)
    {
        VkImageViewCreateInfo view = {};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = m_images[i];
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = m_format.format;
        view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        view.subresourceRange.levelCount = 1;
        view.subresourceRange.layerCount = 1;
        vkCreateImageView(m_device, &view, nullptr, &m_views[i]);

        VkSemaphoreCreateInfo semaphore = {};
        semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        vkCreateSemaphore(m_device, &semaphore, nullptr, &m_render_finished[i]);
    }

    return true;
}

void Context::destroy_swapchain()
{
    for (u32 i = 0; i < m_image_count; ++i)
    {
        vkDestroySemaphore(m_device, m_render_finished[i], nullptr);
        vkDestroyImageView(m_device, m_views[i], nullptr);
        m_render_finished[i] = VK_NULL_HANDLE;
        m_views[i] = VK_NULL_HANDLE;
    }

    vkDestroySwapchainKHR(m_device, m_swapchain, nullptr);
    m_swapchain = VK_NULL_HANDLE;
    m_image_count = 0;
}

bool Context::recreate_swapchain()
{
    vkDeviceWaitIdle(m_device);
    destroy_swapchain();
    return create_swapchain();
}

bool Context::create_frames()
{
    VkCommandPoolCreateInfo pool = {};
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = m_queue_family;
    if (vkCreateCommandPool(m_device, &pool, nullptr, &m_command_pool) != VK_SUCCESS)
    {
        return false;
    }

    VkCommandBufferAllocateInfo allocate = {};
    allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate.commandPool = m_command_pool;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = kFramesInFlight;
    if (vkAllocateCommandBuffers(m_device, &allocate, m_command_buffers) != VK_SUCCESS)
    {
        return false;
    }

    VkSemaphoreCreateInfo semaphore = {};
    semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    VkFenceCreateInfo fence = {};
    fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    for (u32 i = 0; i < kFramesInFlight; ++i)
    {
        vkCreateSemaphore(m_device, &semaphore, nullptr, &m_image_available[i]);
        vkCreateFence(m_device, &fence, nullptr, &m_in_flight[i]);
    }

    return true;
}

// ---- Frames -----------------------------------------------------------------------------------

bool Context::begin_frame(FrameTarget* target)
{
    vkWaitForFences(m_device, 1, &m_in_flight[m_frame_index], VK_TRUE, UINT64_MAX);

    const VkResult acquired = vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX, m_image_available[m_frame_index],
                                                    VK_NULL_HANDLE, &m_image_index);
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR)
    {
        recreate_swapchain();
        return false;
    }
    EMBER_ASSERT(acquired == VK_SUCCESS || acquired == VK_SUBOPTIMAL_KHR);

    vkResetFences(m_device, 1, &m_in_flight[m_frame_index]);

    VkCommandBuffer command_buffer = m_command_buffers[m_frame_index];
    vkResetCommandBuffer(command_buffer, 0);

    VkCommandBufferBeginInfo begin = {};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(command_buffer, &begin);

    VkImageMemoryBarrier to_attachment = {};
    to_attachment.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    to_attachment.srcAccessMask = 0;
    to_attachment.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    to_attachment.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    to_attachment.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    to_attachment.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_attachment.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_attachment.image = m_images[m_image_index];
    to_attachment.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_attachment);

    target->command_buffer = command_buffer;
    target->image = m_images[m_image_index];
    target->view = m_views[m_image_index];
    target->extent = m_extent;
    target->frame_index = m_frame_index;
    return true;
}

void Context::end_frame(bool capture)
{
    VkCommandBuffer command_buffer = m_command_buffers[m_frame_index];

    const VkDeviceSize capture_bytes = static_cast<VkDeviceSize>(m_extent.width) * m_extent.height * 4u;
    m_captured = capture && m_can_capture && ensure_readback(capture_bytes);
    if (capture && !m_captured)
    {
        log::warning(log::Channel::Renderer, "Capture skipped: %s",
                     m_can_capture ? "no readback buffer" : "the surface cannot be a transfer source");
    }

    if (m_captured)
    {
        VkImageMemoryBarrier to_transfer = {};
        to_transfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        to_transfer.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        to_transfer.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        to_transfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        to_transfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_transfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_transfer.image = m_images[m_image_index];
        to_transfer.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_transfer);

        VkBufferImageCopy region = {};
        region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        region.imageExtent = { m_extent.width, m_extent.height, 1 };
        vkCmdCopyImageToBuffer(command_buffer, m_images[m_image_index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               m_readback, 1, &region);
        m_capture_extent = m_extent;
    }

    VkImageMemoryBarrier to_present = {};
    to_present.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    to_present.srcAccessMask = m_captured ? VK_ACCESS_TRANSFER_READ_BIT : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    to_present.dstAccessMask = 0;
    to_present.oldLayout = m_captured ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    to_present.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_present.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_present.image = m_images[m_image_index];
    to_present.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCmdPipelineBarrier(command_buffer,
                         m_captured ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_present);

    vkEndCommandBuffer(command_buffer);

    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;

    VkSubmitInfo submit = {};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &m_image_available[m_frame_index];
    submit.pWaitDstStageMask = &wait_stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command_buffer;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &m_render_finished[m_image_index];
    vkQueueSubmit(m_queue, 1, &submit, m_in_flight[m_frame_index]);

    VkPresentInfoKHR present = {};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &m_render_finished[m_image_index];
    present.swapchainCount = 1;
    present.pSwapchains = &m_swapchain;
    present.pImageIndices = &m_image_index;

    const VkResult presented = vkQueuePresentKHR(m_queue, &present);
    if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR)
    {
        recreate_swapchain();
    }

    m_frame_index = (m_frame_index + 1) % kFramesInFlight;
}

bool Context::read_capture(std::span<u8> rgb)
{
    if (!m_captured)
    {
        return false;
    }

    const usize pixels = static_cast<usize>(m_capture_extent.width) * m_capture_extent.height;
    EMBER_ASSERT(rgb.size() >= pixels * 3);

    vkQueueWaitIdle(m_queue);

    // The buffer is HOST_COHERENT: no invalidate. BGRA (the format create_swapchain prefers) or RGBA.
    const bool bgra = m_format.format == VK_FORMAT_B8G8R8A8_UNORM || m_format.format == VK_FORMAT_B8G8R8A8_SRGB;
    const u8* const in = static_cast<const u8*>(m_readback_mapped);
    for (usize i = 0; i < pixels; ++i)
    {
        rgb[i * 3 + 0] = in[i * 4 + (bgra ? 2 : 0)];
        rgb[i * 3 + 1] = in[i * 4 + 1];
        rgb[i * 3 + 2] = in[i * 4 + (bgra ? 0 : 2)];
    }

    m_captured = false;
    return true;
}

bool Context::ensure_readback(VkDeviceSize bytes)
{
    if (m_readback != VK_NULL_HANDLE && m_readback_size >= bytes)
    {
        return true;
    }

    vkQueueWaitIdle(m_queue);
    destroy_readback();

    VkBufferCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = bytes;
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(m_device, &info, nullptr, &m_readback) != VK_SUCCESS)
    {
        m_readback = VK_NULL_HANDLE;
        return false;
    }

    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(m_device, m_readback, &requirements);

    u32 type = 0;
    if (!find_memory_type(requirements.memoryTypeBits,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &type))
    {
        destroy_readback();
        return false;
    }

    VkMemoryAllocateInfo allocate = {};
    allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = type;
    if (vkAllocateMemory(m_device, &allocate, nullptr, &m_readback_memory) != VK_SUCCESS)
    {
        m_readback_memory = VK_NULL_HANDLE;
        destroy_readback();
        return false;
    }

    vkBindBufferMemory(m_device, m_readback, m_readback_memory, 0);
    vkMapMemory(m_device, m_readback_memory, 0, VK_WHOLE_SIZE, 0, &m_readback_mapped);
    m_readback_size = bytes;
    return true;
}

void Context::destroy_readback()
{
    if (m_readback_memory != VK_NULL_HANDLE)
    {
        vkUnmapMemory(m_device, m_readback_memory);
        vkFreeMemory(m_device, m_readback_memory, nullptr);
    }
    vkDestroyBuffer(m_device, m_readback, nullptr);
    m_readback = VK_NULL_HANDLE;
    m_readback_memory = VK_NULL_HANDLE;
    m_readback_mapped = nullptr;
    m_readback_size = 0;
}

bool Context::find_memory_type(u32 type_bits, VkMemoryPropertyFlags properties, u32* index) const
{
    VkPhysicalDeviceMemoryProperties memory;
    vkGetPhysicalDeviceMemoryProperties(m_physical_device, &memory);

    for (u32 i = 0; i < memory.memoryTypeCount; ++i)
    {
        if ((type_bits & (1u << i)) != 0 && (memory.memoryTypes[i].propertyFlags & properties) == properties)
        {
            *index = i;
            return true;
        }
    }
    return false;
}

} // namespace ember::gfx::vk
