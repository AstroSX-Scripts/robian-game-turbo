#pragma once
#include <EGL/egl.h>
#include <vulkan/vulkan.h>
#include <cstdint>
#include "color_filter.h"

// Motion blur and color correction for virtual guests. Frame generation lives
// in ../FrameGen and shares nothing with this module.
namespace virtual_blur {
struct Settings {
    float strength = 4.f, exposureMs = 16.667f;
    ColorFilter color;
    int scale = 1, timeoutMs = 150, memoryMb = 128;
    bool debug = false, blurLog = false;
    // Post-process anti-aliasing (VIRTUAL_ANTI_ALIASING): an AntiAliasing value.
    int antiAliasing = 0;
    // FXAA: strength is the sub-pixel amount, precision sets the edge
    // thresholds and the edge-end search; both 0..1.
    float fxaaStrength = 0.75f, fxaaPrecision = 0.5f;
    // SMAA preset: 0 low, 1 medium, 2 high, 3 ultra.
    int smaaQuality = 2;
    // Frame blending (VIRTUAL_FRAME_BLENDING): the shutter as a share of one
    // display refresh, 0 (off) to 1. displayHz is the refresh it blends to.
    float frameBlend = 0.f, displayHz = 0.f;
};
Settings settings();
bool enabled();
bool colorCorrectionEnabled();
enum AntiAliasing { AntiAliasOff = 0, AntiAliasFxaa = 1, AntiAliasSmaa = 2 };
// The anti-aliasing in use now, an AntiAliasing value.
int antiAliasing();
// FXAA shader parameters for |options|: sub-pixel amount, edge threshold,
// edge threshold minimum, edge-end search steps.
void fxaaParameters(const Settings& options, float out[4]);
// SMAA preset values for |options|: edge threshold, search steps, diagonal
// search steps, corner rounding.
void smaaParameters(const Settings& options, float out[4]);
// Anti-aliasing over the whole window back buffer (when the window is not
// upscaled: the upscaler filters its smaller input itself).
// |rotated|: the window may be stored pre-rotated.
void drawAntiAliasGles(EGLDisplay display, EGLSurface surface, bool rotated);
// Frame blending: frames that arrive faster than the display refreshes are
// merged into the one it shows. The weight of a frame that follows the
// previous one by |intervalNs|: its share of the shutter, 1 when it fills
// the shutter alone (no blending) or when there is no usable interval.
bool frameBlendEnabled();
float frameBlendWeight(const Settings& options, int64_t intervalNs);
// Blends the window back buffer into the surface's history and draws the
// result back. |intervalNs|: time since the previous frame of this surface,
// 0 to measure it here. |rotated|: the window may be stored pre-rotated.
void drawFrameBlendGles(EGLDisplay display, EGLSurface surface, bool rotated, int64_t intervalNs = 0);
unsigned configGeneration();
void configure(bool value);
void configureSettings(const Settings& value);
// Motion blur of the window back buffer. |intervalNs|: time since the
// previous frame of this surface, 0 to measure it here.
void drawGles(EGLDisplay display, EGLSurface surface, int64_t intervalNs = 0);
// Color correction of the window back buffer. |rotated|: the window may be
// stored pre-rotated.
void drawColorCorrectionGles(EGLDisplay display, EGLSurface surface, bool rotated);
// Spatial upscaler modes, stored as VIRTUAL_UPSCALER in the app config.
enum UpscaleMode { UpscaleOff = 0, UpscaleSgsr = 1, UpscaleSgsrQuality = 2, UpscaleNearest = 3 };
// Upscale the bottom-left inputWidth x inputHeight region of the current
// window back buffer, or the surface's redirect, to the whole buffer. Returns false when the surface
// cannot use the upscaler and should fall back to a reduced window buffer.
// |rotated|: the window may be stored pre-rotated, so a blit from it reads a rotated region.
bool drawUpscaleGles(EGLDisplay display, EGLSurface surface, int inputWidth, int inputHeight, int mode, bool rotated);
// Upscale redirect: the game renders an upscaled window into an offscreen
// framebuffer of the reduced size, used in place of the window's own
// (framebuffer 0), and drawUpscaleGles draws it over the window. Nothing is
// read back from the window, whose buffers a driver may store pre-rotated.
// Returns the framebuffer of (current context, surface), made at that size
// with the window's color format, depth, stencil and multisampling; 0 when
// it cannot be made (the upscale then copies the window).
unsigned upscaleRedirectGles(EGLDisplay display, EGLSurface surface, int inputWidth, int inputHeight, int mode);
// Deletes the redirect of (current context, surface), if any, and those of
// the current context whose surface is gone. A bound one leaves the window bound.
void releaseUpscaleRedirectGles(EGLSurface surface);
// Whether |framebuffer| is a redirect of the current context.
bool isUpscaleRedirectGles(unsigned framebuffer);
// Whether a redirect was ever made in this process.
bool hasUpscaleRedirectsGles();
// True when the current context accepts GLES 3 calls and ESSL 3.00 shaders.
bool currentContextSupportsGles3(EGLDisplay display);
void releaseSurface(EGLDisplay display, EGLSurface surface);
void releaseContext(EGLContext context);
void installVulkan();
// Marks after the work given to |queue| so far, for robian::LowLatency. Only
// where the game owns the queue: inside its present call.
class VulkanMarks {
public:
    explicit VulkanMarks(VkQueue queue) : queue_(queue) {}
    bool mark();
    int wait(int age, int64_t timeoutNs);

private:
    VkQueue queue_;
};
void* routeVulkan(const char* name, void* resolved);
// With a non-zero upscaleTo the swapchain images get that size while the game
// keeps rendering info->imageExtent into their top-left corner; present then
// scales the corner over the image. *upscaled says whether that was set up:
// otherwise the swapchain has the game's own extent.
VkResult createSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* allocator,
                         VkSwapchainKHR* out, PFN_vkCreateSwapchainKHR original, VkExtent2D upscaleTo = {0, 0},
                         bool* upscaled = nullptr);
// upscaleMode applies to upscaled swapchains: Off and Nearest blit the corner
// (bilinear, as the compositor would, or nearest), the SGSR modes run SGSR.
// |outputEffects|: motion blur, frame blending and color correction apply. Off
// for a swapchain that frame generation presents from: they apply to its output.
VkResult present(VkQueue queue, const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR original,
                 int upscaleMode = UpscaleOff, bool outputEffects = true);
}  // namespace virtual_blur
