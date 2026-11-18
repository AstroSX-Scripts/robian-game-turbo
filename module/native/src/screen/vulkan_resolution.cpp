#include "render_resolution.h"
#include "render_window.h"
#include "../settings.h"
#include "../hooks.h"
#include "../log.h"
#include <vulkan/vulkan_android.h>
#include <map>

namespace rtx::screen {
namespace {
Original<PFN_vkCreateAndroidSurfaceKHR> create;
Original<PFN_vkDestroySurfaceKHR> destroy;
Original<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR> capabilities;
Original<PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR> capabilities2;
#ifndef RTX_FRAME_GENERATION
Original<PFN_vkCreateSwapchainKHR> swapchain;
#endif
std::mutex registry;
std::map<VkSurfaceKHR, std::shared_ptr<RenderWindow>> surfaces;
std::shared_ptr<RenderWindow> lookup(VkSurfaceKHR surface) {
    std::lock_guard<std::mutex> lock(registry);
    auto found = surfaces.find(surface);
    return found == surfaces.end() ? nullptr : found->second;
}
VkResult created(VkInstance instance, const VkAndroidSurfaceCreateInfoKHR *info,
                 const VkAllocationCallbacks *allocator, VkSurfaceKHR *out) {
    auto original = create.get();
    if (!original) return VK_ERROR_INITIALIZATION_FAILED;
    auto window = info && out ? trackRenderWindow(info->window) : nullptr;
    if (window) window->apply("Vulkan create");
    VkResult result = original(instance, info, allocator, out);
    if (result == VK_SUCCESS && out && window) {
        window->apply("Vulkan created");
        std::lock_guard<std::mutex> lock(registry);
        surfaces[*out] = window;
    }
    RTX_INFO("[RenderSize] Vulkan Android surface result=%d tracked=%d", result, result == VK_SUCCESS && bool(window));
    return result;
}
void destroyed(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks *allocator) {
    auto original = destroy.get();
    if (!original) return;
    original(instance, surface, allocator);
    std::shared_ptr<RenderWindow> retired;
    {
        std::lock_guard<std::mutex> lock(registry);
        auto found = surfaces.find(surface);
        if (found != surfaces.end()) { retired = std::move(found->second); surfaces.erase(found); }
    }
}
VkResult queried(VkPhysicalDevice device, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR *out) {
    auto original = capabilities.get();
    if (!original) return VK_ERROR_INITIALIZATION_FAILED;
    auto window = lookup(surface);
    if (window) window->apply("Vulkan capabilities");
    VkResult result = original(device, surface, out);
    if (window && result == VK_SUCCESS && out)
        RTX_INFO("[RenderSize] Vulkan surface capabilities actual=%ux%u", out->currentExtent.width, out->currentExtent.height);
    return result;
}
VkResult queried2(VkPhysicalDevice device, const VkPhysicalDeviceSurfaceInfo2KHR *info, VkSurfaceCapabilities2KHR *out) {
    auto original = capabilities2.get();
    if (!original) return VK_ERROR_INITIALIZATION_FAILED;
    auto window = info ? lookup(info->surface) : nullptr;
    if (window) window->apply("Vulkan capabilities2");
    VkResult result = original(device, info, out);
    if (window && result == VK_SUCCESS && out)
        RTX_INFO("[RenderSize] Vulkan surface capabilities2 actual=%ux%u", out->surfaceCapabilities.currentExtent.width, out->surfaceCapabilities.currentExtent.height);
    return result;
}
#ifndef RTX_FRAME_GENERATION
VkResult swapchainCreated(VkDevice device, const VkSwapchainCreateInfoKHR *info,
                          const VkAllocationCallbacks *allocator, VkSwapchainKHR *out) {
    auto original = swapchain.get();
    VkResult result = original ? original(device, info, allocator, out) : VK_ERROR_INITIALIZATION_FAILED;
    observeSwapchain(info, result);
    return result;
}
#endif
}
void observeSwapchain(const VkSwapchainCreateInfoKHR *info, VkResult result) {
    const auto &s = settings().screen;
    if (!(s.fields & Resolution) || !info) return;
    auto window = lookup(info->surface);
    unsigned width = s.width, height = s.height;
    if (window) {
        std::lock_guard<std::mutex> lock(window->mutex);
        width = window->width; height = window->height;
    } else if (info->imageExtent.width > info->imageExtent.height && width < height) std::swap(width, height);
    bool matches = result == VK_SUCCESS && info->imageExtent.width == width && info->imageExtent.height == height;
    RTX_INFO("[RenderSize] Vulkan swapchain actual=%ux%u requested=%ux%u result=%d matches=%d tracked=%d",
        info->imageExtent.width, info->imageExtent.height, width, height, result, matches, bool(window));
}
void registerVulkanResolutionHooks() {
    addHook(hook("libvulkan.so", "vkCreateAndroidSurfaceKHR", created, create));
    addHook(hook("libvulkan.so", "vkDestroySurfaceKHR", destroyed, destroy));
    addHook(hook("libvulkan.so", "vkGetPhysicalDeviceSurfaceCapabilitiesKHR", queried, capabilities));
    addHook(hook("libvulkan.so", "vkGetPhysicalDeviceSurfaceCapabilities2KHR", queried2, capabilities2));
#ifndef RTX_FRAME_GENERATION
    addHook(hook("libvulkan.so", "vkCreateSwapchainKHR", swapchainCreated, swapchain));
#endif
}
}
