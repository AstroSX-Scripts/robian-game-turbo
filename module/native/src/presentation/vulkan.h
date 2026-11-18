#pragma once
#include "common.h"
#include <vulkan/vulkan.h>
namespace rtx::fg { struct State; struct Device; }
namespace rtx::display {
VkResult createDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo *info, const VkAllocationCallbacks *allocator,
    VkDevice *device, PFN_vkCreateDevice original, bool &owned);
void initializeDevice(fg::Device &device, bool owned, PFN_vkGetDeviceProcAddr resolver);
VkResult presentVulkan(fg::State &state, VkQueue queue, const VkPresentInfoKHR *info, PFN_vkQueuePresentKHR original, Kind kind);
void pollVulkan(fg::State &state);
}
