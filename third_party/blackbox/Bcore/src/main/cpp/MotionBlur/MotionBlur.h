#pragma once
#include <EGL/egl.h>
#include <vulkan/vulkan.h>
#include <android/native_window.h>
#include <memory>

namespace virtual_blur {
struct Settings {
    float strength=4.f,exposureMs=16.667f;
    int scale=1,timeoutMs=150,memoryMb=128;
    bool debug=false,log=false;
};
class DirectFrameGen;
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
bool generateOffscreenFrameGles(EGLDisplay display, EGLSurface surface);
void drawFrameGenGles(EGLSurface surface, float phase);
void finishFrameGenGles(EGLDisplay display, EGLSurface surface);
std::shared_ptr<DirectFrameGen> createDirectFrameGen(EGLDisplay display, EGLConfig config,
                                                     EGLContext gameContext, ANativeWindow* window,
                                                     int width, int height, float displayHz);
bool captureDirectFrameGen(const std::shared_ptr<DirectFrameGen>& pipeline,
                           EGLDisplay display, EGLSurface surface);
bool directFrameGenReady(const std::shared_ptr<DirectFrameGen>& pipeline);
bool directFrameGenActive(const std::shared_ptr<DirectFrameGen>& pipeline);
bool directFrameGenFailed(const std::shared_ptr<DirectFrameGen>& pipeline);
void releaseDirectFrameGen(std::shared_ptr<DirectFrameGen>& pipeline);
void releaseSurface(EGLDisplay display, EGLSurface surface);
void releaseContext(EGLContext context);
void installVulkan();
void* routeVulkan(const char* name, void* resolved);
VkResult createSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info,
                        const VkAllocationCallbacks* allocator, VkSwapchainKHR* out,
                        PFN_vkCreateSwapchainKHR original);
VkResult present(VkQueue queue, const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR original);
}
