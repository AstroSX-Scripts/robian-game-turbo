#pragma once
#include <EGL/egl.h>
#include <vulkan/vulkan.h>

namespace virtual_blur {
struct Settings {
    float strength=4.f,exposureMs=16.667f;
    int scale=1,timeoutMs=150,memoryMb=128;
    bool debug=false,log=false;
};
Settings settings();
bool enabled();
unsigned configGeneration();
void configure(bool value);
void configureSettings(const Settings& value);
void drawGles(EGLDisplay display, EGLSurface surface);
void configureFrameGen(int multiplier, bool blending);
bool frameGenEnabled();
int frameGenMultiplier();
bool prepareFrameGenGles(EGLDisplay display, EGLSurface surface);
void drawFrameGenGles(EGLSurface surface, float phase);
void finishFrameGenGles(EGLDisplay display, EGLSurface surface);
void releaseSurface(EGLDisplay display, EGLSurface surface);
void releaseContext(EGLContext context);
void installVulkan();
void* routeVulkan(const char* name, void* resolved);
VkResult createSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info,
                        const VkAllocationCallbacks* allocator, VkSwapchainKHR* out,
                        PFN_vkCreateSwapchainKHR original);
VkResult present(VkQueue queue, const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR original);
}
