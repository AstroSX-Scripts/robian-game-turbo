#pragma once
#include <GLES2/gl2.h>
#include <vulkan/vulkan_core.h>

// Shared EGL/Vulkan resolvers must be hooked once, including when GPU spoofing is off.
void initializeVirtualShortHooks();
void installVirtualGraphicsResolvers();
void* virtualScreenProc(const char* name, void* resolved);
// The engine's function for a Vulkan entry point of a live instance or device, or |resolved|.
void* virtualVulkanProc(const char* name, void* resolved);
// Where the GPU identity has hooked glGetIntegerv of that GLES library (1, 2 or 3):
// its hook then calls |replacement|, and |original| is set. False otherwise.
bool chainGlGetIntegerv(int library, void (*replacement)(GLenum, GLint*), void (**original)(GLenum, GLint*));
void installVirtualPresentationHooks();
