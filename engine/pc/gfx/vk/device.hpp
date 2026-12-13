// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: device.hpp
// Brief: The Vulkan device: instance (with optional validation), the window's surface, the
//        physical and logical device, one graphics queue, VulkanMemoryAllocator, the shared
//        samplers and a one-shot command buffer for init-time work. Vulkan 1.2 with
//        VK_KHR_dynamic_rendering, so it runs on MoltenVK (rendering.md §1.8).
//
// Not RAII, as no gfx::vk type is: init()/shutdown() (create()/destroy()) are explicit, and each
// destructor asserts in Debug builds that its handles were released, so a leak is caught where the
// object dies.
//
// Without a window the device is headless: no surface, no swapchain extension, rendering only
// into its own images (the unit tests run this way).
// ================================================================================================
#pragma once

#include "ember/engine/pc/gfx/vk/vulkan.hpp"
#include "ember/engine/types.hpp"

struct GLFWwindow;

namespace ember::gfx::vk
{

struct DeviceConfig
{
    GLFWwindow* window = nullptr; // nullptr: headless
    bool validation = false;      // the Khronos validation layer, when it is installed
};

class Device final
{
public:
    Device() = default;
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    ~Device(); // asserts shutdown() ran

    bool init(const DeviceConfig& config);
    void shutdown();

    bool headless() const { return m_surface == VK_NULL_HANDLE; }
    bool validation_enabled() const { return m_messenger != VK_NULL_HANDLE; }

    VkInstance instance() const { return m_instance; }
    VkPhysicalDevice physical_device() const { return m_physical_device; }
    VkDevice handle() const { return m_device; }
    VkQueue queue() const { return m_queue; }
    u32 queue_family() const { return m_queue_family; }
    VmaAllocator allocator() const { return m_allocator; }
    VkSurfaceKHR surface() const { return m_surface; }
    GLFWwindow* window() const { return m_window; }
    const VkPhysicalDeviceLimits& limits() const { return m_limits; }

    // Point-sampled and bilinear, both clamped to the edge.
    VkSampler nearest_sampler() const { return m_nearest_sampler; }
    VkSampler linear_sampler() const { return m_linear_sampler; }

    // Whether optimal-tiling images of `format` can have every feature in `features`.
    bool supports_format(VkFormat format, VkFormatFeatureFlags features) const;

    // Init-time work outside the frames: begin_immediate() returns a begun command buffer, and
    // end_immediate() submits it and waits for it. Not for use inside a frame's recording.
    VkCommandBuffer begin_immediate();
    bool end_immediate();

    void wait_idle();

private:
    bool create_instance(bool validation);
    bool pick_device();
    bool create_device();
    bool create_allocator();
    bool create_samplers();
    bool create_immediate();

    GLFWwindow* m_window = nullptr;

    VkInstance m_instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_messenger = VK_NULL_HANDLE;
    VkSurfaceKHR m_surface = VK_NULL_HANDLE;
    VkPhysicalDevice m_physical_device = VK_NULL_HANDLE;
    VkPhysicalDeviceLimits m_limits = {};
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_queue = VK_NULL_HANDLE;
    u32 m_queue_family = 0;
    bool m_portability_subset = false;

    VmaAllocator m_allocator = VK_NULL_HANDLE;
    VkSampler m_nearest_sampler = VK_NULL_HANDLE;
    VkSampler m_linear_sampler = VK_NULL_HANDLE;

    VkCommandPool m_immediate_pool = VK_NULL_HANDLE;
    VkCommandBuffer m_immediate_buffer = VK_NULL_HANDLE;
    VkFence m_immediate_fence = VK_NULL_HANDLE;
    bool m_immediate_open = false;
};

// Warnings and errors the validation layer has reported in this process, across devices.
u32 validation_message_count();

} // namespace ember::gfx::vk
