#pragma once
#include <cstdint>

float virtualFrameGenDisplayCeilingHz();
uint64_t virtualFrameGenConfiguredDisplayPeriod();
#include <vulkan/vulkan_core.h>

// Shared EGL/Vulkan resolvers must be hooked once, including when GPU spoofing is off.
void initializeVirtualShortHooks();
void installVirtualGraphicsResolvers();
void* virtualScreenProc(const char* name, void* resolved);
void installVirtualPresentationHooks();
void recordVirtualFrameGenMetrics(uint64_t generatedSubmitted, uint64_t displayed);
void setVirtualFrameGenDisplayedSourceActive(bool active);
void updateVirtualVulkanFrameRate(VkSurfaceKHR surface, float sourceHz);
