// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: context.hpp
// Brief: The minimal Vulkan context behind the PC renderer backend: instance (with validation in
//        Debug builds when installed), window surface, device, FIFO swapchain and two frames in
//        flight. Vulkan 1.2 with VK_KHR_dynamic_rendering, so it runs on MoltenVK.
//
// Pulled forward from milestone M3 for the game framework; M3 grows it into vk::Device,
// vk::Swapchain and vk::FrameContext (rendering.md §1.8), with VMA for memory.
// ================================================================================================
#pragma once

#include "ember/engine/types.hpp"

#include <volk.h>

#include <span>

namespace ember::sys
{
class Window;
} // namespace ember::sys

namespace ember::gfx::vk
{

constexpr u32 kFramesInFlight = 2;
constexpr u32 kMaxSwapchainImages = 8;

// What a frame records into, between begin_frame() and end_frame().
struct FrameTarget
{
    VkCommandBuffer command_buffer; // Begun; the image is in COLOR_ATTACHMENT_OPTIMAL layout.
    VkImage image;
    VkImageView view;
    VkExtent2D extent;
    u32 frame_index; // 0 .. kFramesInFlight-1: selects per-frame resources.
};

class Context final
{
public:
    Context() = default;
    Context(const Context&) = delete;
    Context& operator=(const Context&) = delete;

    bool init(sys::Window& window, bool enable_validation);
    void shutdown();

    // Waits for the frame slot, acquires a swapchain image and begins its command buffer.
    // Returns false when the swapchain had to be recreated: skip this frame.
    bool begin_frame(FrameTarget* target);

    // Moves the image to PRESENT_SRC, submits and presents (FIFO: paced by the display). With
    // `capture`, the image is first copied into a host-visible buffer for read_capture().
    void end_frame(bool capture = false);

    // The last captured frame as RGB8 rows: waits for the queue, then converts the copy. False
    // when no copy was made (a surface without TRANSFER_SRC, or no memory). `rgb` holds
    // capture_extent()'s width * height * 3 bytes.
    bool read_capture(std::span<u8> rgb);
    VkExtent2D capture_extent() const { return m_capture_extent; }

    VkDevice device() const { return m_device; }
    VkFormat color_format() const { return m_format.format; }

    // A memory type index with every bit of `properties` among `type_bits`, or false.
    bool find_memory_type(u32 type_bits, VkMemoryPropertyFlags properties, u32* index) const;

private:
    bool create_instance(bool enable_validation);
    bool pick_device();
    bool create_device();
    bool create_swapchain();
    void destroy_swapchain();
    bool recreate_swapchain();
    bool create_frames();
    bool ensure_readback(VkDeviceSize bytes);
    void destroy_readback();

    sys::Window* m_window = nullptr;

    VkInstance m_instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_messenger = VK_NULL_HANDLE;
    VkSurfaceKHR m_surface = VK_NULL_HANDLE;
    VkPhysicalDevice m_physical_device = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_queue = VK_NULL_HANDLE;
    u32 m_queue_family = 0;
    bool m_portability_subset = false;

    VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
    VkSurfaceFormatKHR m_format = {};
    VkExtent2D m_extent = {};
    u32 m_image_count = 0;
    VkImage m_images[kMaxSwapchainImages] = {};
    VkImageView m_views[kMaxSwapchainImages] = {};
    VkSemaphore m_render_finished[kMaxSwapchainImages] = {}; // One per image: reused only after its present.

    VkCommandPool m_command_pool = VK_NULL_HANDLE;
    VkCommandBuffer m_command_buffers[kFramesInFlight] = {};
    VkSemaphore m_image_available[kFramesInFlight] = {};
    VkFence m_in_flight[kFramesInFlight] = {};

    u32 m_frame_index = 0;
    u32 m_image_index = 0;

    // Captures: a host-visible buffer the swapchain image is copied into.
    bool m_can_capture = false;
    VkBuffer m_readback = VK_NULL_HANDLE;
    VkDeviceMemory m_readback_memory = VK_NULL_HANDLE;
    void* m_readback_mapped = nullptr;
    VkDeviceSize m_readback_size = 0;
    VkExtent2D m_capture_extent = {};
    bool m_captured = false;
};

} // namespace ember::gfx::vk
