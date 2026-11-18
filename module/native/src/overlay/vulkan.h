#pragma once
#include <vulkan/vulkan.h>
namespace rtx::fg { struct State; struct Device; }
namespace rtx::overlay {
struct Vulkan;
bool supports(VkFormat format);
bool prepareSurface(fg::Device &device, const VkSwapchainCreateInfoKHR &info, VkSwapchainCreateInfoKHR &tuned,
                    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR capabilities, PFN_vkGetPhysicalDeviceFormatProperties format);
bool prepareVulkan(fg::State &state);
bool drawVulkan(fg::State &state, VkImage image, VkImageLayout layout);
VkResult presentVulkan(fg::State &state, VkQueue queue, const VkPresentInfoKHR *info, PFN_vkQueuePresentKHR original);
void releaseVulkan(fg::State &state);
}
