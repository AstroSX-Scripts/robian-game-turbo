#pragma once
#include <vulkan/vulkan.h>
namespace rtx::fg { struct State; struct Device; }
namespace rtx::blur {
struct Vulkan;
bool availableVulkan(const fg::State &state);
bool supportsVulkan(fg::Device &device, const VkSwapchainCreateInfoKHR &info,
                    PFN_vkGetPhysicalDeviceFormatProperties format);
void beginVulkan(fg::State &state);
bool drawVulkan(fg::State &state, VkCommandBuffer command, VkImage image, VkImageLayout layout);
void commitVulkan(fg::State &state);
void discardVulkan(fg::State &state);
void releaseVulkan(fg::State &state);
}
