#pragma once
#include <EGL/egl.h>
#include <vulkan/vulkan.h>
#include <cstdint>

// Motion blur and color correction for virtual guests. Frame generation lives
// in ../FrameGenV2 and shares nothing with this module.
namespace virtual_blur {
struct Settings {
    float strength=4.f,exposureMs=16.667f;
    float colorRed=1.f,colorGreen=1.f,colorBlue=1.f,colorSaturation=1.f;
    int scale=1,timeoutMs=150,memoryMb=128;
    bool debug=false,log=false;
};
Settings settings();
bool enabled();
bool colorCorrectionEnabled();
unsigned configGeneration();
void configure(bool value);
void configureSettings(const Settings& value);
void drawGles(EGLDisplay display, EGLSurface surface);
void drawColorCorrectionGles(EGLDisplay display, EGLSurface surface);
void releaseSurface(EGLDisplay display, EGLSurface surface);
void releaseContext(EGLContext context);
void installVulkan();
void* routeVulkan(const char* name, void* resolved);
VkResult createSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info,
                        const VkAllocationCallbacks* allocator, VkSwapchainKHR* out,
                        PFN_vkCreateSwapchainKHR original);
VkResult present(VkQueue queue, const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR original);
}
