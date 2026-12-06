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
// Spatial upscaler modes, stored as VIRTUAL_UPSCALER in the app config.
enum UpscaleMode { UpscaleOff = 0, UpscaleSgsr = 1, UpscaleSgsrQuality = 2, UpscaleNearest = 3 };
// Upscale the bottom-left inputWidth x inputHeight region of the current
// window back buffer to the whole buffer. Returns false when the surface
// cannot use the upscaler and should fall back to a reduced window buffer.
// |rotated|: the window may be stored pre-rotated, so a blit from it reads a rotated region.
bool drawUpscaleGles(EGLDisplay display, EGLSurface surface, int inputWidth, int inputHeight, int mode, bool rotated);
// True when the current context accepts GLES 3 calls and ESSL 3.00 shaders.
bool currentContextSupportsGles3(EGLDisplay display);
void releaseSurface(EGLDisplay display, EGLSurface surface);
void releaseContext(EGLContext context);
void installVulkan();
void* routeVulkan(const char* name, void* resolved);
// With a non-zero upscaleTo the swapchain images get that size while the game
// keeps rendering info->imageExtent into their top-left corner; present then
// scales the corner over the image. *upscaled says whether that was set up:
// otherwise the swapchain has the game's own extent.
VkResult createSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info,
                        const VkAllocationCallbacks* allocator, VkSwapchainKHR* out,
                        PFN_vkCreateSwapchainKHR original, VkExtent2D upscaleTo = {0, 0},
                        bool* upscaled = nullptr);
// upscaleMode applies to upscaled swapchains: Off and Nearest blit the corner
// (bilinear, as the compositor would, or nearest), the SGSR modes run SGSR.
VkResult present(VkQueue queue, const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR original,
                 int upscaleMode = UpscaleOff);
}
