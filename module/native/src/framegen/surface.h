#pragma once
#include "state.h"

namespace rtx::fg {
const char *presentModeName(VkPresentModeKHR mode);
VkExtent2D workingExtent(VkExtent2D native);
struct SurfaceQueries {
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR capabilities;
    PFN_vkGetPhysicalDeviceFormatProperties format;
    PFN_vkGetPhysicalDeviceImageFormatProperties image;
};
bool prepareSwapchain(Device &device, const SurfaceQueries &queries,
    const VkSwapchainCreateInfoKHR &info, VkSwapchainCreateInfoKHR &tuned, uint32_t &minimumImages);
}
