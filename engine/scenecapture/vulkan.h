#pragma once
// SceneCapture's Vulkan hooks, for the engine's own hook code.
#include <vulkan/vulkan.h>
#include <cstdint>

namespace robian::scene_capture {

// The wrapper for a function found by name, or |resolved| when SceneCapture has
// none or is off.
void* route(const char* name, void* resolved);
// For a function another engine hook owns: a wrapper in front of |original|.
void* behind(const char* name, void* original);
// Hooks the exports of libvulkan nobody owns, then passes every original
// through |chain| (RenderTap).
void installVulkan(void* (*chain)(const char* name, void* original));

// Creates the device with the extensions the capture needs, or as the game
// asked when they are missing or refused.
using CreateDevice = VkResult (*)(PFN_vkCreateDevice, VkPhysicalDevice, const VkDeviceCreateInfo*,
                                  const VkAllocationCallbacks*, VkDevice*);
VkResult createDevice(CreateDevice next, PFN_vkCreateDevice original, VkPhysicalDevice physical,
                      const VkDeviceCreateInfo* info, const VkAllocationCallbacks* allocator, VkDevice* out);
void destroyDevice(VkDevice device);
void destroySwapchain(VkSwapchainKHR swapchain);
// The hooks, for installVulkan (install.cpp).
int hookCount();
const char* hookName(int index);
void* hookWrapper(int index);
void setHook(int index, void* target, void* original);
void* hookOriginal(int index);

// Right before the game's present goes to the driver.
void presenting(const VkPresentInfoKHR& info, int64_t nowNs);

}  // namespace robian::scene_capture
