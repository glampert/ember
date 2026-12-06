// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: vulkan_loader.cpp
// Brief: Finds the Vulkan loader: volk's default search first, then the install locations it
//        misses (Homebrew and the Vulkan SDK on macOS). Hands the result to volk and glfw.
// ================================================================================================

#include "ember/engine/pc/gfx/vk/vulkan_loader.hpp"
#include "ember/engine/log.hpp"

#include <volk.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#if EMBER_PLATFORM_MACOS || EMBER_PLATFORM_LINUX
    #include <dlfcn.h>
#endif // EMBER_PLATFORM_MACOS || EMBER_PLATFORM_LINUX

#include <cstdio>
#include <cstdlib>

namespace ember::gfx::vk
{
namespace
{

static bool s_loaded = false;

#if EMBER_PLATFORM_MACOS

// Opens the loader from a full path and hands its vkGetInstanceProcAddr to volk. The library
// stays open for the life of the process, as volk's own handle does.
bool load_from_path(const char* path)
{
    void* library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (library == nullptr)
    {
        return false;
    }

    void* symbol = dlsym(library, "vkGetInstanceProcAddr");
    if (symbol == nullptr)
    {
        dlclose(library);
        return false;
    }

    volkInitializeCustom(reinterpret_cast<PFN_vkGetInstanceProcAddr>(symbol));
    log::info(log::Channel::Renderer, "Vulkan loader: %s", path);
    return true;
}

bool load_from_known_locations()
{
    // The Vulkan SDK's setup script exports VULKAN_SDK (".../macOS").
    if (const char* sdk = std::getenv("VULKAN_SDK"); sdk != nullptr)
    {
        char path[1024];
        std::snprintf(path, sizeof(path), "%s/lib/libvulkan.1.dylib", sdk);
        if (load_from_path(path))
        {
            return true;
        }
    }

    return load_from_path("/opt/homebrew/lib/libvulkan.1.dylib") || load_from_path("/usr/local/lib/libvulkan.1.dylib");
}

#else // EMBER_PLATFORM_MACOS

bool load_from_known_locations()
{
    return false;
}

#endif // EMBER_PLATFORM_MACOS

} // namespace

bool load_vulkan_loader()
{
    if (s_loaded)
    {
        return true;
    }

    if (volkInitialize() == VK_SUCCESS)
    {
        s_loaded = true;
        return true;
    }

    s_loaded = load_from_known_locations();
    if (!s_loaded)
    {
        log::error(log::Channel::Renderer, "No Vulkan loader found (on macOS: brew install vulkan-loader molten-vk)");
    }

    return s_loaded;
}

void prepare_glfw()
{
    if (load_vulkan_loader())
    {
        glfwInitVulkanLoader(vkGetInstanceProcAddr);
    }
}

} // namespace ember::gfx::vk
