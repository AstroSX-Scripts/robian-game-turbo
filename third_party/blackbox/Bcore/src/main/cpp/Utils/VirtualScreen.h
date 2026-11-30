#pragma once
#include <cstdint>

// Shared EGL/Vulkan resolvers must be hooked once, including when GPU spoofing is off.
void installVirtualGraphicsResolvers();
void* virtualScreenProc(const char* name, void* resolved);
void installVirtualPresentationHooks();
void recordVirtualFrameGenMetrics(uint64_t generatedSubmitted, uint64_t displayed);
void setVirtualFrameGenDisplayedSourceActive(bool active);
