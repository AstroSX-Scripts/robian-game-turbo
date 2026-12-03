#include "fps_limiter.h"
#include "settings.h"
#include "hooks.h"
#include "log.h"
#include "screen/render_resolution.h"
#ifdef RTX_FRAME_GENERATION
#include "lsfg/gles.h"
#endif
#include <EGL/egl.h>
#include <vulkan/vulkan.h>
#include <cerrno>
#include <cmath>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <time.h>

namespace rtx {
namespace {
std::mutex pacing;
uint64_t nextFrame = 0;
uint64_t monotonicNs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return uint64_t(t.tv_sec) * 1000000000 + uint64_t(t.tv_nsec);
}
Original<decltype(&eglSwapBuffers)> swap;
using Damage = EGLBoolean (*)(EGLDisplay, EGLSurface, const EGLint *, EGLint);
Original<Damage> damageKhr, damageExt;
thread_local unsigned eglDepth = 0;
struct EglPace {
    EglPace() { ++eglDepth; }
    ~EglPace() { --eglDepth; }
};
template<class Call> EGLBoolean eglPresented(EGLDisplay display, EGLSurface surface, Call &&original) {
    EglPace scope;
    EGLBoolean result = EGL_FALSE;
    bool handled = false;
    uint64_t started = monotonicNs();
#ifdef RTX_FRAME_GENERATION
    if (eglDepth == 1) handled = lsfg::gles::present(display, surface, swap.get(), result);
#endif
    if (!handled) {
        if (eglDepth == 1) paceFrame();
        result = original();
#ifdef RTX_FRAME_GENERATION
        if (eglDepth == 1) lsfg::gles::observeNative(display, surface, result, monotonicNs() - started);
#endif
    }
    if (result == EGL_TRUE && eglDepth == 1) screen::observeEglSwap(display, surface);
    return result;
}
EGLBoolean swapped(EGLDisplay display, EGLSurface surface) {
    auto original = swap.get();
    return eglPresented(display, surface, [&] { return original ? original(display, surface) : EGL_FALSE; });
}
EGLBoolean damagedKhr(EGLDisplay display, EGLSurface surface, const EGLint *rects, EGLint count) {
    auto original = damageKhr.get();
    return eglPresented(display, surface, [&] { return original ? original(display, surface, rects, count) : EGL_FALSE; });
}
EGLBoolean damagedExt(EGLDisplay display, EGLSurface surface, const EGLint *rects, EGLint count) {
    auto original = damageExt.get();
    return eglPresented(display, surface, [&] { return original ? original(display, surface, rects, count) : EGL_FALSE; });
}
#ifndef RTX_FRAME_GENERATION
Original<PFN_vkQueuePresentKHR> present;
VkResult presented(VkQueue queue, const VkPresentInfoKHR *info) {
    paceFrame(); auto original = present.get();
    return original ? original(queue, info) : VK_ERROR_INITIALIZATION_FAILED;
}
#endif
}
double frameLimitHz() {
    const auto &s = settings();
    if ((s.screen.fields & screen::Fps) && std::isfinite(s.screen.fps) && s.screen.fps >= 1 && s.screen.fps <= 1000)
        return s.screen.fps;
    // Honor legacy manually configured output targets, never treat Game Fps as one.
    return s.screen.fps >= 0 && s.gameFps < 0 ? s.fpsLimit : 0;
}
double gameFrameLimitHz() {
    const auto &s = settings();
    return s.gameFps >= 0 ? double(s.gameFps) : double(s.fpsLimit);
}
uint64_t frameIntervalNs() {
    double limit = gameFrameLimitHz();
    return limit > 0 ? uint64_t(std::ceil(1000000000.0 / limit)) : 0;
}
void paceFrame() {
    uint64_t interval = frameIntervalNs();
    if (!interval) return;
    thread_local bool inPace = false;
    if (inPace) return;
    inPace = true;
    static std::atomic<bool> announced{false};
    if (!announced.exchange(true)) RTX_INFO("[FrameLimit] native presentation pacing active cap=%.3f/s; stable deadlines with small early wake tolerance; generated frames do not consume native pacing slots", gameFrameLimitHz());
    std::lock_guard<std::mutex> lock(pacing);
    uint64_t now = monotonicNs();
    if (!nextFrame || now > nextFrame + interval) nextFrame = now;
    uint64_t deadline = nextFrame;
    uint64_t slack = std::min(uint64_t(1000000), interval / 32);
    uint64_t wakeAt = deadline > slack ? deadline - slack : deadline;
    if (wakeAt > now) {
        timespec wake{time_t(wakeAt / 1000000000), long(wakeAt % 1000000000)};
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &wake, nullptr) == EINTR) {}
    }
    now = monotonicNs();
    nextFrame = deadline + interval;
    if (nextFrame <= now) nextFrame = now + interval;
    inPace = false;
}
void registerFrameLimitHooks() {
    bool generation = false;
#ifdef RTX_FRAME_GENERATION
    generation = eglPresentationHooks();
#endif
    if (!generation && !frameIntervalNs() && !(settings().screen.fields & screen::Resolution)) return;
    if (frameIntervalNs()) RTX_INFO("[FrameLimit] configured source=%.3f/s GAME_FPS=%d SCREEN_FPS=%.3f; independent native and output rates",
        gameFrameLimitHz(), settings().gameFps, (settings().screen.fields & screen::Fps) ? double(settings().screen.fps) : 0.0);
    addHook(hook("libEGL.so", "eglSwapBuffers", swapped, swap));
    addHook(hook("libEGL.so", "eglSwapBuffersWithDamageKHR", damagedKhr, damageKhr));
    addHook(hook("libEGL.so", "eglSwapBuffersWithDamageEXT", damagedExt, damageExt));
#ifndef RTX_FRAME_GENERATION
    addHook(hook("libvulkan.so", "vkQueuePresentKHR", presented, present));
#endif
}
}
