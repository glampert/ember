// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: vulkan.hpp
// Brief: The one way into the Vulkan API for engine/pc/gfx/vk and engine/pc/renderer/vk: volk
//        (function pointers loaded at run time, no SDK link) and then VulkanMemoryAllocator,
//        which sees volk's header and so offers vmaImportVulkanFunctionsFromVolk.
// ================================================================================================
#pragma once

#include <volk.h>

#include <vk_mem_alloc.h>
