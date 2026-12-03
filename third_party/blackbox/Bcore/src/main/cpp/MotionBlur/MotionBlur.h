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
enum FrameGenAlgorithm { FG_BLEND=0, FG_BALANCED=1, FG_ULTRA=2, FG_MIDPOINT=3,
    FG_TEMPORAL=4, FG_PREDICTIVE=5, FG_CAMERA=6, FG_UI=7, FG_LAYER=8,
    FG_HYBRID=9, FG_DEBUG=10, FG_ALGORITHM_COUNT=11 };
void configureFrameGen(int multiplier, bool blending, int algorithm=-1);
int frameGenAlgorithm();
bool frameGenEnabled();
int frameGenMultiplier();
bool frameGenUsesBlending();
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
