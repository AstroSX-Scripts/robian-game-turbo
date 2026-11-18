#include "state.h"
#include "errors.h"
#include "../gles.h"
#include "../shaders.h"
#include "../../settings.h"
#include "../../fps_limiter.h"
#include "../../log.h"
#include "../../hooks.h"
#include "../../null_fg/gles.h"
#include "../../overlay/gles.h"
#include "../../motion_blur/gles.h"
#include "../../presentation/gles.h"
#include <map>
#include <atomic>
#include <set>
#include <exception>
#include <unistd.h>

namespace rtx::lsfg::gles {
namespace {
using Key = std::pair<EGLDisplay, EGLSurface>;
std::mutex registry;
std::map<Key, std::shared_ptr<State>> states;
std::set<Key> windows;
bool hooksReady = false;
struct Restore {
    EGLDisplay display;
    EGLSurface draw, read;
    EGLContext context;
    bool restored = true;
    Restore() : display(api().EglGetCurrentDisplay()), draw(api().EglGetCurrentSurface(EGL_DRAW)),
        read(api().EglGetCurrentSurface(EGL_READ)), context(api().EglGetCurrentContext()) {}
    bool apply() {
        if (restored) return true;
        restored = api().EglMakeCurrent(display, draw, read, context) == EGL_TRUE;
        if (!restored) { RTX_ERROR("[LSFG.EGL] failed to restore application EGL context"); applicationEglError(EGL_CONTEXT_LOST); }
        return restored;
    }
    ~Restore() { if (!restored) apply(); }
};
std::shared_ptr<State> lookup(EGLDisplay display, EGLSurface surface) {
    std::lock_guard<std::mutex> lock(registry);
    auto found = states.find({display, surface});
    return found == states.end() ? nullptr : found->second;
}
bool eligible(EGLDisplay display, EGLSurface surface, EGLContext context, VkExtent2D &extent, EGLConfig &config) {
    auto &a = api();
    { std::lock_guard<std::mutex> lock(registry); if (!windows.count({display, surface})) return false; }
    if (context == EGL_NO_CONTEXT || a.EglGetCurrentDisplay() != display || a.EglGetCurrentSurface(EGL_DRAW) != surface ||
        a.EglGetCurrentSurface(EGL_READ) != surface || a.EglQueryAPI() != EGL_OPENGL_ES_API) return false;
    EGLint width = 0, height = 0, id = 0, type = 0, count = 0;
    if (!a.EglQuerySurface(display, surface, EGL_WIDTH, &width) || !a.EglQuerySurface(display, surface, EGL_HEIGHT, &height) ||
        width < 64 || height < 64 || uint64_t(width) * height > 8388608 || !a.EglQueryContext(display, context, EGL_CONFIG_ID, &id) ||
        !a.EglQueryContext(display, context, EGL_CONTEXT_CLIENT_TYPE, &type) || type != EGL_OPENGL_ES_API) return false;
    EGLint major = 0;
    if (!a.EglQueryContext(display, context, EGL_CONTEXT_CLIENT_VERSION, &major) || major < 2) return false;
    const char *extensions = a.EglQueryString(display, EGL_EXTENSIONS);
    if (!extension(extensions, settings().nullFg || settings().fpsOverlay || motionBlurEnabled() ? "EGL_KHR_fence_sync" : "EGL_ANDROID_native_fence_sync") ||
        !extension(extensions, "EGL_KHR_wait_sync")) return false;
    if (!settings().fpsOverlay && !motionBlurEnabled() && !settings().nullFg && (!extension(extensions, "EGL_ANDROID_image_native_buffer") ||
        !extension(extensions, "EGL_ANDROID_get_native_client_buffer"))) return false;
    if (extension(extensions, "EGL_EXT_protected_content")) {
        EGLint protectedSurface = EGL_FALSE, protectedContext = EGL_FALSE;
        if (!a.EglQuerySurface(display, surface, EGL_PROTECTED_CONTENT_EXT, &protectedSurface) ||
            !a.EglQueryContext(display, context, EGL_PROTECTED_CONTENT_EXT, &protectedContext)) return false;
        if (protectedSurface || protectedContext) return false;
    }
    if (!a.EglGetConfigs(display, nullptr, 0, &count) || count < 1 || count > 4096) return false;
    std::vector<EGLConfig> configs(count);
    if (!a.EglGetConfigs(display, configs.data(), count, &count)) return false;
    config = nullptr;
    for (auto candidate : configs) {
        EGLint current = 0; a.EglGetConfigAttrib(display, candidate, EGL_CONFIG_ID, &current);
        if (current == id) { config = candidate; break; }
    }
    if (!config) return false;
    EGLint surfaceTypes = 0, red = 0, green = 0, blue = 0, alpha = 0, renderable = 0, samples = 0;
    a.EglGetConfigAttrib(display, config, EGL_SURFACE_TYPE, &surfaceTypes);
    a.EglGetConfigAttrib(display, config, EGL_RED_SIZE, &red); a.EglGetConfigAttrib(display, config, EGL_GREEN_SIZE, &green);
    a.EglGetConfigAttrib(display, config, EGL_BLUE_SIZE, &blue); a.EglGetConfigAttrib(display, config, EGL_ALPHA_SIZE, &alpha);
    a.EglGetConfigAttrib(display, config, EGL_RENDERABLE_TYPE, &renderable);
    a.EglGetConfigAttrib(display, config, EGL_SAMPLES, &samples);
    if (!(renderable & EGL_OPENGL_ES3_BIT_KHR) || !(surfaceTypes & EGL_WINDOW_BIT) || !(surfaceTypes & EGL_PBUFFER_BIT) || red != 8 || green != 8 || blue != 8 || (alpha != 8 && alpha != 0) || (samples && alpha != 8)) return false;
    extent = {uint32_t(width), uint32_t(height)};
    return true;
}
template<class Match> void retire(Match &&match) {
    std::unique_ptr<ErrorScope> errors;
    if (api().loaded.load() && errorHooksReady()) errors = std::make_unique<ErrorScope>();
    std::vector<std::shared_ptr<State>> removed;
    {
        std::lock_guard<std::mutex> lock(registry);
        for (auto it = states.begin(); it != states.end();) {
            if (match(*it->second)) { removed.push_back(it->second); it = states.erase(it); }
            else ++it;
        }
    }
    for (auto &state : removed) {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->disabled = true;
        if (state->gpu.frame.display.initialized) {
            display::pollGles(*state); display::expire(state->gpu.frame.display,true); display::report(state->gpu.frame.display,true);
        }
        state->release();
    }
}
}
void registerHooks() {
    if (eglPresentationHooks()) registerErrorHooks();
}
void finishHooks() {
    if (!eglPresentationHooks()) return;
    finishErrorHooks();
    hooksReady = errorHooksReady();
    for (const char *name : {"eglQuerySurface", "eglDestroySurface", "eglDestroyContext", "eglTerminate"}) {
        void *symbol = findSymbol("libEGL.so", name);
        if (!symbol || findOriginalSymbol("libEGL.so", name) == symbol) hooksReady = false;
    }
    void *damage = findSymbol("libEGL.so", "eglSetDamageRegionKHR");
    if (damage && findOriginalSymbol("libEGL.so", "eglSetDamageRegionKHR") == damage) hooksReady = false;
    if (!hooksReady) RTX_WARN("[%s.EGL] lifecycle/damage/error hooks incomplete; GLES generation bypassed", settings().nullFg ? "NullFG" : "LSFG");
    else if (eglFrameGeneration() && !settings().nullFg) RTX_INFO("[LSFG.EGL] GLES bridge hooks armed; real EGL/Vulkan sharing checks pending");
    if (motionBlurEnabled()) RTX_INFO("[MotionBlur.EGL] hooks ready=%d; private GLES directional effect selected", int(hooksReady));
    if (settings().fpsOverlay) RTX_INFO("[FPSOverlay.EGL] hooks ready=%d; native and generated submission counter selected", int(hooksReady));
    if (settings().nullFg) RTX_INFO("[NullFG.EGL] hooks ready=%d generationAllowed=%d target=%.3f; GLES x2 requires a positive FPS target; no Vulkan sharing requirement", int(hooksReady), int(framegenPolicyAllowsGeneration()), frameLimitHz());
}
void createdSurface(EGLDisplay display, EGLSurface surface) {
    std::lock_guard<std::mutex> lock(registry);
    if (windows.size() < 256) windows.insert({display, surface});
}
bool wantsBufferAgeReset(EGLDisplay display, EGLSurface surface) {
    if (!hooksReady || !eglPresentationHooks() || (!settings().fpsOverlay && !motionBlurEnabled() && !settings().nullFg && !shaders())) return false;
    std::lock_guard<std::mutex> lock(registry);
    return windows.count({display, surface});
}
void observeNative(EGLDisplay display, EGLSurface surface, EGLBoolean result, uint64_t duration) {
    auto state = lookup(display, surface);
    if (!state || result != EGL_TRUE) return;
    std::lock_guard<std::mutex> lock(state->mutex);
    ++state->gpu.frame.nativePresents;
    fg::observeNativePresent(state->gpu.frame, duration);
    state->report();
}
void retireSurface(EGLDisplay display, EGLSurface surface) {
    { std::lock_guard<std::mutex> lock(registry); windows.erase({display, surface}); }
    retire([&](State &s) { return s.display == display && s.surface == surface; });
}
void retireContext(EGLDisplay display, EGLContext context) { retire([&](State &s) { return s.display == display && s.application == context; }); }
void retireDisplay(EGLDisplay display) {
    {
        std::lock_guard<std::mutex> lock(registry);
        for (auto it = windows.begin(); it != windows.end();) { if (it->first == display) it = windows.erase(it); else ++it; }
    }
    retire([&](State &s) { return s.display == display; });
}
void State::report() {
    if (!settings().nullFg && !settings().lsfg.stats) return;
    auto &s = gpu.frame;
    uint64_t now = fg::nowNs();
    if (!s.reportTime) { s.reportTime = now; s.reportNative = s.nativePresents; s.reportGenerated = s.generatedPresents; return; }
    if (now - s.reportTime < 2000000000ull) return;
    double seconds = double(now - s.reportTime) / 1e9;
    if (settings().nullFg) {
        RTX_INFO("[NullFG.EGL] native=%llu generated=%llu nativeSubmit=%.1f/s generatedSubmit=%.1f/s outputSubmit=%.1f/s maxMultiplier=x2; not app-rendered or displayed FPS",
            static_cast<unsigned long long>(s.nativePresents), static_cast<unsigned long long>(s.generatedPresents),
            double(s.nativePresents - s.reportNative) / seconds, double(s.generatedPresents - s.reportGenerated) / seconds,
            double(s.nativePresents - s.reportNative + s.generatedPresents - s.reportGenerated) / seconds);
        const auto &p = s.performance;
        RTX_INFO("[NullFG.EGL] CPU enqueue avg ms capture=%.3f motion=%.3f resolve=%.3f swap=%.3f; asynchronous GPU time is not measured",
            p.capture.milliseconds(), p.motion.milliseconds(), p.interpolation.milliseconds(), p.present.milliseconds());
        s.performance = {};
        s.reportTime = now; s.reportNative = s.nativePresents; s.reportGenerated = s.generatedPresents;
        return;
    }
    RTX_INFO("[LSFG.EGL] submitted native=%llu generated=%llu nativeSubmit=%.1f/s generatedSubmit=%.1f/s gpuBusy=%llu phase=%s; not displayed FPS",
        static_cast<unsigned long long>(s.nativePresents), static_cast<unsigned long long>(s.generatedPresents),
        double(s.nativePresents - s.reportNative) / seconds, double(s.generatedPresents - s.reportGenerated) / seconds,
        static_cast<unsigned long long>(s.gpuBusySkips), fg::adaptivePhaseName(s.adaptive.phase));
    s.reportTime = now; s.reportNative = s.nativePresents; s.reportGenerated = s.generatedPresents;
}
static bool presentNativeOverlay(State &state, decltype(&eglSwapBuffers) swap, EGLBoolean &result) {
    if ((!settings().fpsOverlay && !blur::availableGles(state)) || state.presentationFailed) {
        if (!settings().nullFg) return false;
        paceFrame(); result=display::swapGles(state,swap,display::Kind::Native);
        if (result==EGL_TRUE) ++state.gpu.frame.nativePresents;
        else applicationEglError(api().EglGetError());
        state.report(); return true;
    }
    auto &a = api();
    Restore restore;
    if (!state.presentationReady) {
        restore.restored = false;
        if (!state.initializePresentation()) {
            state.disabled = true;
            RTX_WARN("[FPSOverlay.EGL] private presentation setup failed; native presentation retained");
            if (!restore.apply()) { result = EGL_FALSE; return true; }
            state.release(); state.presentationFailed = true; return false;
        }
        if (!restore.apply()) { result = EGL_FALSE; state.disabled = true; return true; }
    }
    EGLSyncKHR applicationFence = contextFence(state.display);
    if (applicationFence == EGL_NO_SYNC_KHR) return false;
    restore.restored = false;
    if (!state.bindPrivate(state.surface) || !waitContextFence(state.display, applicationFence)) {
        if (applicationFence != EGL_NO_SYNC_KHR) a.DestroySync(state.display, applicationFence);
        if (!restore.apply()) { result = EGL_FALSE; state.disabled = true; return true; }
        return false;
    }
    overlay::drawGles(state);
    EGLSyncKHR privateFence = contextFence(state.display);
    if (privateFence == EGL_NO_SYNC_KHR) a.Finish();
    if (!restore.apply()) {
        if (privateFence != EGL_NO_SYNC_KHR) a.DestroySync(state.display, privateFence);
        result = EGL_FALSE; state.disabled = true; return true;
    }
    if (privateFence != EGL_NO_SYNC_KHR && !waitContextFence(state.display, privateFence)) {
        result = EGL_FALSE; state.disabled = true; applicationEglError(EGL_CONTEXT_LOST); return true;
    }
    uint64_t started = fg::nowNs();
    paceFrame(); result = display::swapGles(state, swap, display::Kind::Native);
    uint64_t duration = fg::nowNs() - started;
    if (result == EGL_TRUE) {
        ++state.gpu.frame.nativePresents;
        fg::observeNativePresent(state.gpu.frame, duration);
    } else applicationEglError(a.EglGetError());
    state.report();
    return true;
}
static bool presentImpl(EGLDisplay display, EGLSurface surface, decltype(&eglSwapBuffers) swap, EGLBoolean &result) {
    if (!swap || !hooksReady || !eglPresentationHooks() || (!settings().fpsOverlay && !motionBlurEnabled() && !settings().nullFg && !shaders()) || !api().load()) return false;
    ErrorScope errors;
    EGLContext application = api().EglGetCurrentContext();
    auto state = lookup(display, surface);
    VkExtent2D size{}; EGLConfig config = nullptr;
    EGLint width = 0, height = 0;
    auto &a = api();
    bool cached = state && state->application == application && a.EglGetCurrentDisplay() == display &&
        a.EglGetCurrentSurface(EGL_DRAW) == surface && a.EglGetCurrentSurface(EGL_READ) == surface &&
        a.EglQuerySurface(display, surface, EGL_WIDTH, &width) && a.EglQuerySurface(display, surface, EGL_HEIGHT, &height) &&
        width == int(state->extent.width) && height == int(state->extent.height);
    if (cached) { size = state->extent; config = state->config; }
    if (!cached && !eligible(display, surface, application, size, config)) {
        static std::atomic<bool> reported{false};
        if (!reported.exchange(true)) RTX_WARN("[%s.EGL] surface bypass surface=%p context=%p: requires GLES2+, GLES3-capable RGB(A)8888 window+pbuffer config, unprotected content and GPU fence extensions; other surfaces are evaluated independently", motionBlurEnabled() ? "MotionBlur" : settings().nullFg ? "NullFG" : "LSFG", surface, application);
        return false;
    }
    if (state && (state->application != application || state->extent.width != size.width || state->extent.height != size.height)) {
        retire([&](State &s) { return s.display == display && s.surface == surface; }); state.reset();
    }
    if (!state) {
        state = std::make_shared<State>();
        state->display = display; state->surface = surface; state->application = application; state->extent = size; state->config = config;
        display::identify(state->gpu.frame.display,"EGL",uint64_t(uintptr_t(surface)));
        state->gpu.frame.extent = state->gpu.frame.workExtent = size; state->gpu.frame.multiplier = framegenMultiplier();
        std::lock_guard<std::mutex> lock(registry);
        if (states.size() >= 4 || !windows.count({display, surface})) return false;
        states[{display, surface}] = state;
    }
    std::lock_guard<std::mutex> lock(state->mutex);
    if (state->disabled) return presentNativeOverlay(*state, swap, result);
    auto &s = state->gpu.frame;
    uint64_t now = fg::nowNs(), delta = state->lastCall ? now - state->lastCall : 0;
    state->lastCall = now;
    bool generation = eglFrameGeneration() && (settings().nullFg || shaders());
    bool selected=generation && fg::chooseGeneration(s, now, delta);
    display::decision(s,"EGL",delta,selected);
    if (!selected) { s.history = false; return presentNativeOverlay(*state, swap, result); }
    Restore restore;
    auto fallback = [&]() {
        if (!restore.apply()) { state->disabled = true; result = EGL_FALSE; return true; }
        if (state->disabled) state->release();
        return presentNativeOverlay(*state, swap, result);
    };
    if (!state->initialized) {
        restore.restored = false;
        bool initialized = false;
        try { initialized = state->initialize(); }
        catch (const std::exception &error) { RTX_WARN("[LSFG.EGL] initialization exception: %s", error.what()); }
        if (!initialized) {
            state->disabled = true;
            RTX_WARN("[%s.EGL] initialization failed EGL=0x%x; native presentation retained", settings().nullFg ? "NullFG" : "LSFG", api().EglGetError()); return fallback();
        }
        if (!restore.apply()) { state->disabled = true; result = EGL_FALSE; return true; }
        state->lastCall = fg::nowNs();
        fg::targetResourcesPrepared(s, state->lastCall);
    }
    if (settings().nullFg) {
        if (delta > fg::historyGapNs()) { s.history = false; ++s.historyResets; }
        EGLSyncKHR applicationFence = contextFence(display);
        if (applicationFence == EGL_NO_SYNC_KHR) { state->disabled = true; RTX_WARN("[NullFG.EGL] application fence creation failed"); return fallback(); }
        restore.restored = false;
        if (!state->bindPrivate(surface) || !waitContextFence(display, applicationFence)) {
            if (applicationFence != EGL_NO_SYNC_KHR) api().DestroySync(display, applicationFence);
            state->disabled = true; RTX_WARN("[NullFG.EGL] private context handoff failed"); return fallback();
        }
        bool handled = nullfg::presentGles(*state, swap, result);
        EGLSyncKHR privateFence = contextFence(display);
        if (privateFence == EGL_NO_SYNC_KHR) { api().Finish(); state->disabled = true; RTX_WARN("[NullFG.EGL] private fence creation failed; generation disabled"); }
        if (!restore.apply()) {
            if (privateFence != EGL_NO_SYNC_KHR) api().DestroySync(display, privateFence);
            result = EGL_FALSE; state->disabled = true; return true;
        }
        if (privateFence != EGL_NO_SYNC_KHR && !waitContextFence(display, privateFence)) {
            result = EGL_FALSE; state->disabled = true; applicationEglError(EGL_CONTEXT_LOST); return true;
        }
        state->report();
        if (state->disabled) state->release();
        return handled || presentNativeOverlay(*state, swap, result);
    }
    if (!state->gpu.complete()) { ++s.gpuBusySkips; s.history = false; return presentNativeOverlay(*state, swap, result); }
    if (state->cleanupCaptureFd >= 0) { close(state->cleanupCaptureFd); state->cleanupCaptureFd = -1; }
    if (delta > fg::historyGapNs()) s.history = false;
    int applicationFd = exportFence(display);
    if (applicationFd < 0) {
        state->disabled = true; s.history = false;
        RTX_WARN("[LSFG.EGL] application GPU fence export failed; native presentation retained"); return fallback();
    }
    restore.restored = false;
    if (!state->bindPrivate(surface) || !waitFence(display, applicationFd)) {
        if (applicationFd >= 0) close(applicationFd);
        state->disabled = true;
        RTX_WARN("[LSFG.EGL] private context application-fence handoff failed; native presentation retained"); return fallback();
    }
    int captureFd = -1;
    if (!state->capture(captureFd)) {
        if (captureFd >= 0) close(captureFd);
        state->disabled = true; s.history = false;
        RTX_WARN("[LSFG.EGL] native capture/fence failed; native presentation retained"); return fallback();
    }
    uint32_t count = s.history ? fg::generatedFrameBudget(s) : 0;
    bool submitted = false;
    try { submitted = state->gpu.record(state->input, state->output, count) && state->gpu.submitCapture(captureFd, count == 0); }
    catch (const std::exception &error) { RTX_WARN("[LSFG.EGL] command preparation exception: %s", error.what()); }
    if (captureFd >= 0) close(captureFd);
    if (!submitted) {
        state->disabled = true; s.history = false;
        RTX_WARN("[LSFG.EGL] command preparation/submission failed; native presentation retained"); return fallback();
    }
    s.writeIndex = 1 - s.writeIndex; s.history = true;
    if (!count) { return fallback(); }
    uint64_t workStart = fg::nowNs();
    bool okay = true, touched = false;
    for (uint32_t i = 0; i < count; ++i) {
        int readyFd = -1;
        if (!state->gpu.submitOutput(i, count, state->readFd, readyFd)) {
            if (readyFd >= 0) close(readyFd);
            okay = false; break;
        }
        if (!waitFence(display, readyFd) || !state->draw(state->output.texture)) { okay = false; break; }
        touched = true;
        state->readFd = exportFence(display);
        if (state->readFd < 0) { okay = false; break; }
        overlay::drawGles(*state);
        EGLBoolean generated = swap(display, surface);
        if (generated != EGL_TRUE) { api().EglGetError(); okay = false; break; }
        ++s.generatedPresents;
        if (s.generatedPresents == 1) RTX_INFO("[LSFG.EGL] first generated frame submitted: target=x%u; submission is not displayed FPS", s.multiplier);
    }
    if (!okay) {
        state->disabled = true; s.history = false; state->gpu.finish();
        RTX_WARN("[LSFG.EGL] generation/presentation failed; generation disabled, restoring native image");
    }
    bool nativeReady = waitFence(display, state->cleanupCaptureFd) && state->draw(state->input.texture);
    if (!nativeReady && !touched) { return fallback(); }
    if (nativeReady) {
        overlay::drawGles(*state);
        paceFrame(); result = swap(display, surface);
        if (result == EGL_TRUE) ++s.nativePresents;
        else applicationEglError(api().EglGetError());
    } else { result = EGL_FALSE; applicationEglError(EGL_CONTEXT_LOST); }
    state->captureReadFd = exportFence(display);
    if (state->captureReadFd < 0) { api().Finish(); state->disabled = true; s.history = false; }
    if (!restore.apply()) { result = EGL_FALSE; state->disabled = true; }
    fg::observeGenerationCost(s, fg::nowNs() - workStart);
    state->report();
    if (state->disabled) state->release();
    return true;
}
bool present(EGLDisplay display, EGLSurface surface, decltype(&eglSwapBuffers) swap, EGLBoolean &result) {
    try { return presentImpl(display, surface, swap, result); }
    catch (const std::exception &error) {
        RTX_WARN("[LSFG.EGL] bridge exception: %s; native presentation retained", error.what());
        return false;
    }
}
}
