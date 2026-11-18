#include "frame_pacing.h"
#include "config.h"
#include "hooks.h"
#include "log.h"
#include <EGL/egl.h>
#include <vulkan/vulkan.h>
#include <atomic>
#include <chrono>
#include <mutex>
#include <unordered_map>

namespace rtx {
namespace pacing_detail {
Original<decltype(&eglSwapInterval)> interval;
Original<decltype(&eglSwapBuffers)> swap;
Original<PFN_vkQueuePresentKHR> present;
struct Tracker { uint64_t previous = 0, start = 0; unsigned intervals = 0; };
std::mutex trackerMutex;
std::unordered_map<uintptr_t, Tracker> trackers;
std::atomic<float> frameMs{16.0f};
uint64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
void recordFrame(uintptr_t stream, uint64_t now) {
    std::lock_guard<std::mutex> lock(trackerMutex);
    auto &tracker = trackers[stream];
    if (!tracker.previous || now <= tracker.previous) { tracker = {now, now, 0}; return; }
    float ms = float(now - tracker.previous) / 1e6f;
    tracker.previous = now;
    frameMs.store(frameMs.load(std::memory_order_relaxed) * 0.85f + ms * 0.15f,
                  std::memory_order_relaxed);
    if (++tracker.intervals >= config::fpsLogIntervals) {
        double elapsed = double(now - tracker.start) / 1e9;
        RTX_INFO("[FPS_Telemetry] submission rate=%.1f FPS, EMA=%.2f ms", tracker.intervals / elapsed, frameMs.load());
        tracker.start = now; tracker.intervals = 0;
    }
}
EGLBoolean swapInterval(EGLDisplay display, EGLint requested) {
    auto original = interval.get();
    EGLint selected = config::unlockEglInterval ? 0 : requested;
    RTX_INFO("[FrameUnlock] eglSwapInterval %d -> %d (driver may clamp)", requested, selected);
    return original ? original(display, selected) : EGL_FALSE;
}
EGLBoolean swapBuffers(EGLDisplay display, EGLSurface surface) {
    auto original = swap.get();
    EGLBoolean result = original ? original(display, surface) : EGL_FALSE;
    if (result == EGL_TRUE) recordFrame(reinterpret_cast<uintptr_t>(surface), nowNs());
    return result;
}
VkResult queuePresent(VkQueue queue, const VkPresentInfoKHR *info) {
    auto original = present.get();
    VkResult result = original ? original(queue, info) : VK_ERROR_INITIALIZATION_FAILED;
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR)
        recordFrame(reinterpret_cast<uintptr_t>(queue), nowNs());
    return result;
}
}
float frameTimeMs() { return pacing_detail::frameMs.load(std::memory_order_relaxed); }
void registerFramePacingHooks() {
    using namespace pacing_detail;
    if (config::unlockEglInterval) addHook(hook("libEGL.so", "eglSwapInterval", swapInterval, interval));
    addHook(hook("libEGL.so", "eglSwapBuffers", swapBuffers, swap));
    addHook(hook("libvulkan.so", "vkQueuePresentKHR", queuePresent, present));
}
}
