#pragma once
#include <EGL/egl.h>
#include <vulkan/vulkan_core.h>

// MSAA limit for virtual apps (VIRTUAL_MSAA), read once at launch: multisampled
// OpenGL ES windows and framebuffers, and Vulkan images, render passes and
// pipelines get at most that many samples.
namespace virtual_msaa {
// The config to create a context or surface with in place of |config|: the
// same but for fewer samples, when the limit asks for it and one exists.
EGLConfig config(EGLDisplay display, EGLConfig config);
// Our replacement for an EGL or GL entry point resolved by name, else nullptr.
void* route(const char* name, void* resolved);
// The most samples allowed: 0 for no limit, 1 for none.
int limit();

// Vulkan (msaa_vulkan.cpp).
void installVulkan();
void deviceCreated(VkPhysicalDevice physical, VkDevice device);
void deviceDestroyed(VkDevice device);
void* routeVulkan(const char* name, void* resolved);
// Replaces the original behind each Vulkan hook with |chain|'s wrapper of it.
void chainVulkan(void* (*chain)(const char* name, void* original));
}  // namespace virtual_msaa
