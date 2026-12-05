#pragma once
#include <EGL/egl.h>
#include <vulkan/vulkan.h>
#include <android/native_window.h>
#include <memory>
#include <cstdint>

namespace virtual_blur {
struct Settings {
    float strength=4.f,exposureMs=16.667f;
    float colorRed=1.f,colorGreen=1.f,colorBlue=1.f,colorSaturation=1.f;
    int scale=1,timeoutMs=150,memoryMb=128;
    bool debug=false,log=false;
};
class DirectFrameGen;
Settings settings();
bool enabled();
bool colorCorrectionEnabled();
unsigned configGeneration();
void configure(bool value);
void configureSettings(const Settings& value);
void drawGles(EGLDisplay display, EGLSurface surface);
void drawColorCorrectionGles(EGLDisplay display, EGLSurface surface);
// Spatial upscaler modes, stored as VIRTUAL_UPSCALER in the app config.
enum UpscaleMode { UpscaleOff = 0, UpscaleSgsr = 1, UpscaleSgsrQuality = 2, UpscaleNearest = 3 };
// Upscale the bottom-left inputWidth x inputHeight region of the current
// window back buffer to the whole buffer. Returns false when the surface
// cannot use the upscaler and should fall back to a reduced window buffer.
bool drawUpscaleGles(EGLDisplay display, EGLSurface surface, int inputWidth, int inputHeight, int mode);
// True when the current context accepts GLES 3 calls and ESSL 3.00 shaders.
bool currentContextSupportsGles3(EGLDisplay display);
void configureFrameGen(int multiplier);
bool frameGenEnabled();
int frameGenMultiplier();
bool prepareFrameGenGles(EGLDisplay display, EGLSurface surface, int outputFrames);
bool generateOffscreenFrameGles(EGLDisplay display, EGLSurface surface);
void drawFrameGenGles(EGLSurface surface, float phase);
void finishFrameGenGles(EGLDisplay display, EGLSurface surface);
std::shared_ptr<DirectFrameGen> createDirectFrameGen(EGLDisplay display, EGLConfig config,
                                                     EGLContext gameContext, ANativeWindow* window,
                                                     int width, int height, int clientVersion, float displayHz);
bool captureDirectFrameGen(const std::shared_ptr<DirectFrameGen>& pipeline);
void drainDirectCaptureImports();
void recordDirectSourceTiming(const std::shared_ptr<DirectFrameGen>& pipeline,uint64_t capture,uint64_t pace,uint64_t swap,uint64_t hook);
bool directFrameGenActive(const std::shared_ptr<DirectFrameGen>& pipeline);
bool directFrameGenFailed(const std::shared_ptr<DirectFrameGen>& pipeline);
void releaseDirectFrameGen(std::shared_ptr<DirectFrameGen>& pipeline);
void releaseSurface(EGLDisplay display, EGLSurface surface);
void releaseContext(EGLContext context);
void installVulkan();
void* routeVulkan(const char* name, void* resolved);
VkResult createSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info,
                        const VkAllocationCallbacks* allocator, VkSwapchainKHR* out,
                        PFN_vkCreateSwapchainKHR original, unsigned spareImages);
VkResult present(VkQueue queue, const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR original, float displayHz);
}
