#pragma once
#include <EGL/egl.h>
#include <vulkan/vulkan.h>

namespace rtx::screen {
void registerEglResolutionHooks();
void registerVulkanResolutionHooks();
void observeEglSwap(EGLDisplay display, EGLSurface surface);
void observeSwapchain(const VkSwapchainCreateInfoKHR *info, VkResult result);
}
