// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: vulkan_loader.hpp
// Brief: Finds and opens the Vulkan loader library once per process, through volk.
//
// Both glfw (window surface, required instance extensions) and the Vulkan backend need the
// loader, and both look for it by bare library name only. On macOS that misses Homebrew's
// /opt/homebrew/lib and the Vulkan SDK, so this tries those locations as well and hands the
// result to glfw (glfwInitVulkanLoader) and to volk.
// ================================================================================================
#pragma once

namespace ember::gfx::vk
{

// Loads the Vulkan loader into volk (vkGetInstanceProcAddr and the global functions). Safe to
// call more than once; returns false if no loader was found.
bool load_vulkan_loader();

// Loads the Vulkan loader and hands it to glfw, which otherwise searches by bare name only. Call
// before glfwInit (sys::Window does). Without a loader glfw keeps its own search and the context
// reports the failure later.
void prepare_glfw();

} // namespace ember::gfx::vk
