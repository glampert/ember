// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: device.cpp
// Brief: Vulkan instance, surface, device, queue, VMA, samplers and the immediate command buffer.
// ================================================================================================

#include "ember/engine/pc/gfx/vk/device.hpp"

#include "ember/engine/assert.hpp"
#include "ember/engine/log.hpp"
#include "ember/engine/pc/gfx/vk/check.hpp"
#include "ember/engine/pc/gfx/vk/vulkan_loader.hpp"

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

VkSampler create_sampler(VkDevice device, VkFilter filter)
{
    VkSamplerCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter = filter;
    info.minFilter = filter;
    info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.maxLod = 0.0f;

    VkSampler sampler = VK_NULL_HANDLE;
    return check(vkCreateSampler(device, &info, nullptr, &sampler), "vkCreateSampler") ? sampler : VK_NULL_HANDLE;
}

} // namespace

u32 validation_message_count()
{
    return s_validation_messages;
}

// ---- Init and shutdown ------------------------------------------------------------------------

Device::~Device()
{
    EMBER_ASSERT_MSG(m_instance == VK_NULL_HANDLE && m_device == VK_NULL_HANDLE,
                     "vk::Device destroyed without shutdown()");
}

bool Device::init(const DeviceConfig& config)
{
    EMBER_VERIFY_MSG(m_device == VK_NULL_HANDLE, "Vulkan device initialized twice");
    m_window = config.window;

    if (!load_vulkan_loader())
    {
        log::error(log::Channel::Renderer, "No Vulkan loader found");
        return false;
    }

    if (!create_instance(config.validation) || !pick_device() || !create_device() || !create_allocator() ||
        !create_samplers() || !create_immediate())
    {
        shutdown();
        return false;
    }

    return true;
}

void Device::shutdown()
{
    if (m_device != VK_NULL_HANDLE)
    {
        vkDeviceWaitIdle(m_device);

        vkDestroyFence(m_device, m_immediate_fence, nullptr);
        vkDestroyCommandPool(m_device, m_immediate_pool, nullptr);
        vkDestroySampler(m_device, m_linear_sampler, nullptr);
        vkDestroySampler(m_device, m_nearest_sampler, nullptr);
        m_immediate_fence = VK_NULL_HANDLE;
        m_immediate_pool = VK_NULL_HANDLE;
        m_immediate_buffer = VK_NULL_HANDLE;
        m_linear_sampler = VK_NULL_HANDLE;
        m_nearest_sampler = VK_NULL_HANDLE;

        if (m_allocator != VK_NULL_HANDLE)
        {
            vmaDestroyAllocator(m_allocator);
            m_allocator = VK_NULL_HANDLE;
        }

        vkDestroyDevice(m_device, nullptr);
        m_device = VK_NULL_HANDLE;
    }

    if (m_instance != VK_NULL_HANDLE)
    {
        // Headless instances never enable the surface extension: its functions are null there.
        if (m_surface != VK_NULL_HANDLE)
        {
            vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
            m_surface = VK_NULL_HANDLE;
        }

        if (m_messenger != VK_NULL_HANDLE)
        {
            vkDestroyDebugUtilsMessengerEXT(m_instance, m_messenger, nullptr);
            m_messenger = VK_NULL_HANDLE;
            log::info(log::Channel::Renderer, "Vulkan validation: %u messages", s_validation_messages);
        }

        vkDestroyInstance(m_instance, nullptr);
        m_instance = VK_NULL_HANDLE;
    }

    m_physical_device = VK_NULL_HANDLE;
    m_queue = VK_NULL_HANDLE;
    m_window = nullptr;
}

bool Device::create_instance(bool validation)
{
    const char* extensions[kMaxNames];
    u32 extension_count = 0;

    if (m_window != nullptr)
    {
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
    if (validation)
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
        info.enabledExtensionCount = extension_count - 1; // VK_EXT_debug_utils was added last.
        debug_utils = false;
        result = vkCreateInstance(&info, nullptr, &m_instance);
    }

    if (!check(result, "vkCreateInstance"))
    {
        m_instance = VK_NULL_HANDLE;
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
        if (check(vkCreateDebugUtilsMessengerEXT(m_instance, &messenger, nullptr, &m_messenger),
                  "vkCreateDebugUtilsMessengerEXT"))
        {
            log::info(log::Channel::Renderer, "Vulkan validation layers enabled");
        }
        else
        {
            m_messenger = VK_NULL_HANDLE;
        }
    }

    if (m_window != nullptr &&
        !check(glfwCreateWindowSurface(m_instance, m_window, nullptr, &m_surface), "glfwCreateWindowSurface"))
    {
        m_surface = VK_NULL_HANDLE;
        return false;
    }

    return true;
}

bool Device::pick_device()
{
    VkPhysicalDevice devices[16];
    u32 count = 16;
    vkEnumeratePhysicalDevices(m_instance, &count, devices);

    const bool needs_present = m_surface != VK_NULL_HANDLE;

    bool found = false;
    for (u32 i = 0; i < count; ++i)
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(devices[i], &properties);

        if (properties.apiVersion < VK_API_VERSION_1_2 ||
            !has_device_extension(devices[i], VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME) ||
            (needs_present && !has_device_extension(devices[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME)))
        {
            continue;
        }

        VkQueueFamilyProperties families[16];
        u32 family_count = 16;
        vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &family_count, families);

        for (u32 family = 0; family < family_count; ++family)
        {
            VkBool32 present = VK_TRUE;
            if (needs_present)
            {
                vkGetPhysicalDeviceSurfaceSupportKHR(devices[i], family, m_surface, &present);
            }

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
        log::error(log::Channel::Renderer, "No Vulkan 1.2 device with dynamic rendering%s",
                   needs_present ? " and presentation" : "");
        return false;
    }

    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(m_physical_device, &properties);
    m_limits = properties.limits;
    log::info(log::Channel::Renderer, "Vulkan device: %s (API %u.%u.%u)%s", properties.deviceName,
              VK_API_VERSION_MAJOR(properties.apiVersion), VK_API_VERSION_MINOR(properties.apiVersion),
              VK_API_VERSION_PATCH(properties.apiVersion), needs_present ? "" : ", headless");

    m_portability_subset = has_device_extension(m_physical_device, kPortabilitySubset);
    return true;
}

bool Device::create_device()
{
    const f32 priority = 1.0f;

    VkDeviceQueueCreateInfo queue = {};
    queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue.queueFamilyIndex = m_queue_family;
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;

    const char* extensions[kMaxNames];
    u32 extension_count = 0;
    add_name(extensions, &extension_count, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
    if (m_surface != VK_NULL_HANDLE)
    {
        add_name(extensions, &extension_count, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }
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

    if (!check(vkCreateDevice(m_physical_device, &info, nullptr, &m_device), "vkCreateDevice"))
    {
        m_device = VK_NULL_HANDLE;
        return false;
    }

    volkLoadDevice(m_device);
    vkGetDeviceQueue(m_device, m_queue_family, 0, &m_queue);
    return true;
}

bool Device::create_allocator()
{
    VmaAllocatorCreateInfo info = {};
    info.vulkanApiVersion = VK_API_VERSION_1_2;
    info.instance = m_instance;
    info.physicalDevice = m_physical_device;
    info.device = m_device;

    VmaVulkanFunctions functions = {};
    if (!check(vmaImportVulkanFunctionsFromVolk(&info, &functions), "vmaImportVulkanFunctionsFromVolk"))
    {
        return false;
    }
    info.pVulkanFunctions = &functions;

    if (!check(vmaCreateAllocator(&info, &m_allocator), "vmaCreateAllocator"))
    {
        m_allocator = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

bool Device::create_samplers()
{
    m_nearest_sampler = create_sampler(m_device, VK_FILTER_NEAREST);
    m_linear_sampler = create_sampler(m_device, VK_FILTER_LINEAR);
    return m_nearest_sampler != VK_NULL_HANDLE && m_linear_sampler != VK_NULL_HANDLE;
}

bool Device::create_immediate()
{
    VkCommandPoolCreateInfo pool = {};
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool.queueFamilyIndex = m_queue_family;
    if (!check(vkCreateCommandPool(m_device, &pool, nullptr, &m_immediate_pool), "vkCreateCommandPool"))
    {
        m_immediate_pool = VK_NULL_HANDLE;
        return false;
    }

    VkCommandBufferAllocateInfo allocate = {};
    allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate.commandPool = m_immediate_pool;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    if (!check(vkAllocateCommandBuffers(m_device, &allocate, &m_immediate_buffer), "vkAllocateCommandBuffers"))
    {
        return false;
    }

    VkFenceCreateInfo fence = {};
    fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    if (!check(vkCreateFence(m_device, &fence, nullptr, &m_immediate_fence), "vkCreateFence"))
    {
        m_immediate_fence = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

// ---- Queries and immediate work ---------------------------------------------------------------

bool Device::supports_format(VkFormat format, VkFormatFeatureFlags features) const
{
    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(m_physical_device, format, &properties);
    return (properties.optimalTilingFeatures & features) == features;
}

VkCommandBuffer Device::begin_immediate()
{
    EMBER_ASSERT_MSG(!m_immediate_open, "immediate command buffer begun twice");

    vkResetCommandBuffer(m_immediate_buffer, 0);

    VkCommandBufferBeginInfo begin = {};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(m_immediate_buffer, &begin);

    m_immediate_open = true;
    return m_immediate_buffer;
}

bool Device::end_immediate()
{
    EMBER_ASSERT(m_immediate_open);
    m_immediate_open = false;

    if (!check(vkEndCommandBuffer(m_immediate_buffer), "vkEndCommandBuffer"))
    {
        return false;
    }

    VkSubmitInfo submit = {};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &m_immediate_buffer;

    vkResetFences(m_device, 1, &m_immediate_fence);
    if (!check(vkQueueSubmit(m_queue, 1, &submit, m_immediate_fence), "vkQueueSubmit (immediate)"))
    {
        return false;
    }
    return check(vkWaitForFences(m_device, 1, &m_immediate_fence, VK_TRUE, UINT64_MAX), "vkWaitForFences (immediate)");
}

void Device::wait_idle()
{
    if (m_device != VK_NULL_HANDLE)
    {
        vkDeviceWaitIdle(m_device);
    }
}

} // namespace ember::gfx::vk
