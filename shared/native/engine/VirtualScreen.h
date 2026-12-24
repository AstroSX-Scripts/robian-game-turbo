#pragma once
#include <vulkan/vulkan_core.h>

// Shared EGL/Vulkan resolvers must be hooked once, including when GPU spoofing is off.
void initializeVirtualShortHooks();
void installVirtualGraphicsResolvers();
void* virtualScreenProc(const char* name, void* resolved);
// The engine's function for a Vulkan entry point of a live instance or device, or |resolved|.
void* virtualVulkanProc(const char* name, void* resolved);
void installVirtualPresentationHooks();
