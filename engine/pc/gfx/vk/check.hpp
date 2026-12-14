// ================================================================================================
// Ember Engine: A PlayStation 2 Game Engine
// License: MIT OR Apache-2.0
// File: check.hpp
// Brief: VkResult handling: a failed call is logged by name (VK_ERROR_OUT_OF_DEVICE_MEMORY, not
//        -2) and reported as false.
// ================================================================================================
#pragma once

#include "ember/engine/pc/gfx/vk/vulkan.hpp"

namespace ember::gfx::vk
{

// The enumerator's name, or "VK_RESULT_UNKNOWN".
const char* result_name(VkResult result);

// True for VK_SUCCESS. Anything else is logged as "<what> failed: <name>" and returns false.
// `what` is a function name, or a call's text, of which only the name (up to '(') is logged.
bool check(VkResult result, const char* what);

} // namespace ember::gfx::vk

// Checks a call returning VkResult, named in the log by itself:
//
//   if (!EMBER_VK_CHECK(vkCreateFence(device, &info, nullptr, &fence))) // "vkCreateFence failed: ..."
//
// For a result already in a variable, call check(result, "vkAcquireNextImageKHR") directly.
#define EMBER_VK_CHECK(call) ::ember::gfx::vk::check((call), #call)
