#include "VirtualScreen.h"
#include "GlesRaster.h"
#include "../MotionBlur/MotionBlur.h"
#include "Dobby/dobby.h"
#include <jni.h>
#include <android/log.h>
#include <android/native_window.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>
#include <dlfcn.h>
#include <atomic>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <deque>
#include <unordered_set>
#include <memory>
#include <mutex>
#include <time.h>
#include <fstream>
#include <string>
#include <cstdlib>
#include <cstdio>
#include <unistd.h>

namespace {
std::atomic<int> requestedWidth{0}, requestedHeight{0};
std::atomic<int64_t> interval{0};
std::atomic<float> physicalMaxRefreshRate{0.f};
std::atomic<bool> bypassVsync{false};
std::string liveConfigPath;
std::atomic<int64_t> nextLiveConfigCheckNs{0};
std::atomic<bool> swapIntervalLogged{false};
std::atomic<bool> fpsOverlayEnabled{false};
std::atomic<uint64_t> nativePresents{0}, generatedPresents{0}, offscreenGenerations{0};
std::atomic<uint64_t> displayedPresents{0};
std::atomic<uint32_t> displayedMetricSources{0};
std::mutex displayTimestampMutex;
std::deque<int64_t> recentDisplayTimestamps;
std::unordered_set<int64_t> recentDisplayTimestampSet;
std::atomic<int64_t> lastFpsPublishNs{0};
int64_t nowNs();
void publishFpsIfDue() {
    if (!fpsOverlayEnabled.load() || liveConfigPath.empty()) return;
    int64_t now = nowNs(), last = lastFpsPublishNs.load();
    if (!last) { lastFpsPublishNs.compare_exchange_strong(last, now); return; }
    if (now - last < 1000000000LL || !lastFpsPublishNs.compare_exchange_strong(last, now)) return;
    double seconds = double(now - last) / 1000000000.0;
    int native = int(std::lround(nativePresents.exchange(0) / seconds));
    int extra = int(std::lround(generatedPresents.exchange(0) / seconds));
    int internal = int(std::lround(offscreenGenerations.exchange(0) / seconds));
    const int displayed = displayedMetricSources.load() > 0
        ? int(std::lround(displayedPresents.exchange(0) / seconds)) : -1;
    if (displayed < 0) displayedPresents = 0;
    std::string path = liveConfigPath + ".fps." + std::to_string(getpid());
    std::string temporary = path + ".tmp";
    { std::ofstream output(temporary, std::ios::trunc); if (!output) return; output << native << ' ' << extra << ' ' << internal << ' ' << displayed << '\n'; }
    std::rename(temporary.c_str(), path.c_str());
}
void recordFps(bool generated, bool offscreen = false) {
    if (!fpsOverlayEnabled.load() || liveConfigPath.empty()) return;
    (generated ? generatedPresents : nativePresents).fetch_add(1);
    if (offscreen) offscreenGenerations.fetch_add(1);
    publishFpsIfDue();
}
void refreshLiveConfig() {
    if (liveConfigPath.empty()) return;
    const int64_t now = nowNs();
    int64_t next = nextLiveConfigCheckNs.load();
    if (now < next || !nextLiveConfigCheckNs.compare_exchange_strong(next, now + 250000000LL)) return;
    std::ifstream input(liveConfigPath);
    if (!input) return;
    std::string line; float fps = 0.f; bool maxFps = false, blur = false, frameGen = false, blending = true, showFps = false, unlockFps = false; int frameGenLevel = 2;
    auto options = virtual_blur::settings();
    while (std::getline(input, line)) {
        auto split = line.find('='); if (split == std::string::npos) continue;
        auto key = line.substr(0, split), value = line.substr(split + 1);
        if (key == "SCREEN_FPS") {
            maxFps = value == "Max" || value == "max";
            char* end = nullptr; fps = std::strtof(value.c_str(), &end); if (end == value.c_str()) fps = 0.f;
        }
        else if (key == "VIRTUAL_MOTION_BLUR") blur = value == "true";
        else if (key == "VIRTUAL_FRAMEGEN_X2") frameGen = value == "true";
        else if (key == "VIRTUAL_FRAMEGEN_LEVEL") {
            int level = std::atoi(value.c_str());
            frameGenLevel = level == 4 || level == 8 || level == 16 ? level : 2;
        }
        else if (key == "VIRTUAL_FRAMEGEN_BLEND") blending = value == "true";
        else if (key == "VIRTUAL_FPS_OVERLAY") showFps = value == "true";
        else if (key == "VIRTUAL_UNLOCK_FPS") unlockFps = value == "true";
        else if (key == "VIRTUAL_MOTION_BLUR_DEBUG") options.debug = value == "true";
        else if (key == "VIRTUAL_MOTION_BLUR_LOG") options.log = value == "true";
        else if (key == "VIRTUAL_MOTION_BLUR_STRENGTH") options.strength = std::clamp(std::strtof(value.c_str(), nullptr), 0.f, 8.f);
        else if (key == "VIRTUAL_MOTION_BLUR_EXPOSURE_MS") options.exposureMs = std::clamp(std::strtof(value.c_str(), nullptr), 1.f, 50.f);
        else if (key == "VIRTUAL_MOTION_BLUR_HISTORY_SCALE") options.scale = std::clamp(std::atoi(value.c_str()), 1, 4);
        else if (key == "VIRTUAL_MOTION_BLUR_TIMEOUT_MS") options.timeoutMs = std::clamp(std::atoi(value.c_str()), 16, 250);
        else if (key == "VIRTUAL_MOTION_BLUR_MEMORY_MB") options.memoryMb = std::clamp(std::atoi(value.c_str()), 8, 128);
    }
    const bool hasFpsTarget = std::isfinite(fps) && fps > 0.f && fps <= 1000.f;
    interval = hasFpsTarget ? int64_t(std::ceil(1000000000.0 / fps)) : 0;
    bypassVsync = maxFps || (hasFpsTarget && unlockFps);
    if (!showFps && fpsOverlayEnabled.exchange(false)) {
        nativePresents = 0; generatedPresents = 0; offscreenGenerations = 0; displayedPresents = 0;
        lastFpsPublishNs = 0;
    } else if (showFps && !fpsOverlayEnabled.exchange(true)) {
        nativePresents = 0; generatedPresents = 0; offscreenGenerations = 0; displayedPresents = 0;
        lastFpsPublishNs = 0;
    }
    if (virtual_blur::enabled() != blur) virtual_blur::configure(blur);
    virtual_blur::configureFrameGen(frameGen ? frameGenLevel : 0, blending);
    const auto previous = virtual_blur::settings();
    if (previous.strength != options.strength || previous.exposureMs != options.exposureMs ||
        previous.scale != options.scale || previous.timeoutMs != options.timeoutMs ||
        previous.memoryMb != options.memoryMb || previous.debug != options.debug ||
        previous.log != options.log) virtual_blur::configureSettings(options);
}
bool installed = false;
thread_local bool internalRendering = false;
using Geometry = decltype(&ANativeWindow_setBuffersGeometry);
Geometry geometry = nullptr;
using SetWindowFrameRate = int32_t (*)(ANativeWindow*, float, int8_t);
SetWindowFrameRate setWindowFrameRate = nullptr;
decltype(&eglCreateWindowSurface) createEgl = nullptr;
PFNEGLCREATEPLATFORMWINDOWSURFACEPROC createPlatform = nullptr;
PFNEGLCREATEPLATFORMWINDOWSURFACEEXTPROC createPlatformExt = nullptr;
decltype(&eglDestroySurface) destroyEgl = nullptr;
decltype(&eglDestroyContext) destroyContext = nullptr;
decltype(&eglMakeCurrent) makeCurrentEgl = nullptr;
decltype(&eglSwapInterval) swapIntervalEgl = nullptr;
decltype(&eglQuerySurface) queryEgl = nullptr;
decltype(&eglQueryString) queryStringEgl = nullptr;
decltype(&eglSurfaceAttrib) surfaceAttribEgl = nullptr;
decltype(&glViewport) viewportGl = nullptr;
decltype(&glScissor) scissorGl = nullptr;
decltype(&glBindFramebuffer) bindGl = nullptr;
decltype(&glViewport) viewportGl1 = nullptr, viewportGl3 = nullptr;
decltype(&glScissor) scissorGl1 = nullptr, scissorGl3 = nullptr;
decltype(&glBindFramebuffer) bindGl3 = nullptr;
rgt::GlesRaster raster;
decltype(&eglGetCurrentDisplay) currentDisplay = nullptr;
decltype(&eglGetCurrentSurface) currentSurface = nullptr;
decltype(&eglSwapBuffers) swapEgl = nullptr;
PFNEGLSWAPBUFFERSWITHDAMAGEKHRPROC swapDamageKhr = nullptr;
PFNEGLSWAPBUFFERSWITHDAMAGEEXTPROC swapDamageExt = nullptr;
PFNEGLGETNEXTFRAMEIDANDROIDPROC getNextFrameIdAndroid = nullptr;
PFNEGLGETFRAMETIMESTAMPSANDROIDPROC getFrameTimestampsAndroid = nullptr;
PFNEGLGETFRAMETIMESTAMPSUPPORTEDANDROIDPROC getFrameTimestampSupportedAndroid = nullptr;
PFN_vkCreateAndroidSurfaceKHR createVk = nullptr;
PFN_vkDestroySurfaceKHR destroyVk = nullptr;
PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR capsVk = nullptr;
PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR caps2Vk = nullptr;
PFN_vkCreateSwapchainKHR swapchainVk = nullptr;
PFN_vkQueuePresentKHR presentVk = nullptr;

int64_t nowNs() {
    timespec time{};
    clock_gettime(CLOCK_MONOTONIC, &time);
    return int64_t(time.tv_sec) * 1000000000LL + time.tv_nsec;
}
struct Pacer {
    std::mutex mutex;
    int64_t next = 0;
    enum class GenerationPhase { Measure, InGameTrial, InGameActive, Direct };
    enum class GenerationDecision { None, InGame, Direct };
    GenerationPhase generationPhase = GenerationPhase::Measure;
    int generationLevel = 0;
    int generationSamples = 0;
    int64_t generationWindowStart = 0;
    int64_t generationLastEntry = 0;
    int64_t generationTargetInterval = -1;
    const int64_t generationWarmupUntil = nowNs() + 2000000000LL;
    bool generationBypassVsync = false;
    bool directRejected = false;
    double nativeBaseline = 0.0;
    GenerationDecision decideGeneration(int level) {
        const int64_t now = nowNs();
        std::lock_guard<std::mutex> lock(mutex);
        if (level <= 1) {
            generationLevel = 0;
            generationPhase = GenerationPhase::Measure;
            generationWindowStart = 0;
            generationLastEntry = 0;
            generationTargetInterval = -1;
            generationBypassVsync = false;
            generationSamples = 0;
            nativeBaseline = 0.0;
            directRejected = false;
            return GenerationDecision::None;
        }
        // Ignore activity-start bursts and the first frames after an EGLSurface is
        // created. A fresh per-surface baseline starts only after this warm-up.
        if (now < generationWarmupUntil) return GenerationDecision::None;
        const int64_t currentInterval = interval.load();
        const bool currentBypass = bypassVsync.load();
        if (generationPhase == GenerationPhase::Direct) {
            generationLastEntry = now;
            return GenerationDecision::Direct;
        }
        if (directRejected) return GenerationDecision::InGame;
        if (level != generationLevel || generationTargetInterval != currentInterval ||
            generationBypassVsync != currentBypass || !generationWindowStart ||
            ((generationPhase == GenerationPhase::Measure || generationPhase == GenerationPhase::InGameTrial) &&
             now - generationLastEntry > 5000000000LL)) {
            generationLevel = level;
            generationTargetInterval = currentInterval;
            generationBypassVsync = currentBypass;
            generationPhase = GenerationPhase::Measure;
            generationWindowStart = now;
            generationSamples = 0;
            nativeBaseline = 0.0;
        }
        generationLastEntry = now;
        ++generationSamples;
        const int64_t elapsed = now - generationWindowStart;
        if (generationPhase == GenerationPhase::Measure) {
            if (elapsed < 1500000000LL || generationSamples < 12) return GenerationDecision::None;
            nativeBaseline = double(generationSamples - 1) * 1000000000.0 / elapsed;
            generationPhase = GenerationPhase::InGameTrial;
            generationWindowStart = now;
            generationSamples = 1;
            __android_log_print(ANDROID_LOG_INFO, "VirtualFrameGen",
                "Adaptive backend baseline %.1f source FPS; testing in-game x%d",
                nativeBaseline, level);
            return GenerationDecision::InGame;
        }
        const int64_t probe = generationPhase == GenerationPhase::InGameTrial ? 1000000000LL : 1500000000LL;
        if (elapsed >= probe && generationSamples >= 6) {
            const double nativeRate = double(generationSamples - 1) * 1000000000.0 / elapsed;
            if (nativeRate < nativeBaseline * 0.92 && nativeBaseline - nativeRate > 3.0) {
                generationPhase = GenerationPhase::Direct;
                __android_log_print(ANDROID_LOG_WARN, "VirtualFrameGen",
                    "backend transition IN_GAME->DIRECT_DISPLAY: source %.1f -> %.1f FPS with x%d; generation remains enabled",
                    nativeBaseline, nativeRate, level);
                return GenerationDecision::Direct;
            }
            nativeBaseline = std::max(nativeBaseline, nativeRate);
            generationPhase = GenerationPhase::InGameActive;
            generationWindowStart = now;
            generationSamples = 1;
        }
        return generationPhase == GenerationPhase::Direct ? GenerationDecision::Direct : GenerationDecision::InGame;
    }
    void directUnavailable(const char* reason) {
        std::lock_guard<std::mutex> lock(mutex);
        if (generationPhase != GenerationPhase::Direct) return;
        generationPhase = GenerationPhase::InGameActive;
        directRejected = true;
        generationWindowStart = nowNs();
        generationSamples = 0;
        __android_log_print(ANDROID_LOG_ERROR, "VirtualFrameGen",
            "Direct Display unsupported (%s); keeping In-Game generation active", reason ? reason : "unknown capability");
    }
    void wait() {
        int64_t step = interval.load();
        if (!step) return;
        std::lock_guard<std::mutex> lock(mutex);
        int64_t now = nowNs();
        if (next > now) {
            timespec deadline{time_t(next / 1000000000LL), long(next % 1000000000LL)};
            while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, nullptr) == EINTR) {}
        }
        // Use actual wake time so scheduler delays cannot cause a burst above the cap.
        next = nowNs() + step;
    }
};
struct FrameGenTiming {
    int64_t lastEntry = 0, lastReport = 0;
    int64_t entryGap = 0, prepare = 0, pacing = 0, firstSwap = 0, extraDraws = 0, extraSwaps = 0, hook = 0;
    int64_t maxHook = 0;
    int samples = 0, gapSamples = 0;
    uint64_t generatedSubmitted = 0, displayPresented = 0;
    bool hasDisplayMetric = false;
    void record(int64_t start, int64_t prepareNs, int64_t pacingNs,
                int64_t firstSwapNs, int64_t extraDrawNs, int64_t extraSwapNs, int64_t end,
                bool trackedWindow, bool offscreen, uint64_t generatedFrames,
                uint64_t displayedFrames, bool displayedMetricAvailable) {
        if (lastEntry && start - lastEntry < 1000000000LL) { entryGap += start - lastEntry; ++gapSamples; }
        else if (samples) { samples = gapSamples = 0; generatedSubmitted = displayPresented = 0; hasDisplayMetric = false; entryGap = prepare = pacing = firstSwap = extraDraws = extraSwaps = hook = maxHook = 0; lastReport = start; }
        lastEntry = start;
        if (!lastReport) lastReport = start;
        ++samples;
        prepare += prepareNs; pacing += pacingNs; firstSwap += firstSwapNs;
        extraDraws += extraDrawNs; extraSwaps += extraSwapNs; hook += end - start;
        generatedSubmitted += generatedFrames;
        displayPresented += displayedFrames;
        hasDisplayMetric = hasDisplayMetric || displayedMetricAvailable;
        maxHook = std::max(maxHook, end - start);
        if (end - lastReport < 500000000LL || samples < 2) return;
        const double elapsedSeconds = double(end - lastReport) / 1000000000.0;
        const double sourceRate = elapsedSeconds > 0.0 ? samples / elapsedSeconds : 0.0;
        const int multiplier = virtual_blur::frameGenMultiplier();
        const double configuredSourceTarget = interval.load() > 0
            ? 1000000000.0 / double(interval.load()) : sourceRate;
        const double requestedTotalTarget = configuredSourceTarget * multiplier;
        const double requestedGeneratedTarget = configuredSourceTarget * std::max(0, multiplier - 1);
        const double divisor = 1000000.0 * samples;
        const double displayedRate = hasDisplayMetric
            ? displayPresented * 1000000000.0 / (end - lastReport) : -1.0;
        __android_log_print(ANDROID_LOG_INFO, "VirtualFrameGenTiming",
            "api=GLES backend=IN_GAME sourceHookFPS=%.1f requestedTotalOutputFPS=%.1f requestedGeneratedFPS=%.1f generatedSubmitFPS=%.1f totalSubmitFPS=%.1f displayedFPS=%.1f displayedMetric=%s supportedDisplayMax=%.1fHz ingress=%.2fms hook=%.2fms maxHook=%.2fms prepare=%.2fms pace=%.2fms swap1=%.2fms drawExtra=%.2fms swapsExtra=%.2fms x%d tracked=%d offscreen=%d",
            sourceRate, requestedTotalTarget, requestedGeneratedTarget,
            generatedSubmitted * 1000000000.0 / (end - lastReport),
            (samples + generatedSubmitted) * 1000000000.0 / (end - lastReport),
            displayedRate, hasDisplayMetric ? "egl-display-present" : "unavailable",
            physicalMaxRefreshRate.load(), gapSamples ? entryGap / (1000000.0 * gapSamples) : 0.0,
            hook / divisor, maxHook / 1000000.0, prepare / divisor, pacing / divisor,
            firstSwap / divisor, extraDraws / divisor, extraSwaps / divisor,
            virtual_blur::frameGenMultiplier(), trackedWindow ? 1 : 0, offscreen ? 1 : 0);
        samples = gapSamples = 0; generatedSubmitted = displayPresented = 0; hasDisplayMetric = false; entryGap = prepare = pacing = firstSwap = extraDraws = extraSwaps = hook = maxHook = 0;
        lastReport = end;
    }
};
struct Window {
    ANativeWindow* native;
    int width, height, sourceWidth, sourceHeight;
    EGLConfig eglConfig = EGL_NO_CONFIG_KHR;
    std::shared_ptr<virtual_blur::DirectFrameGen> directFrameGen;
    Pacer pacer;
    struct PendingDisplayFrame { EGLuint64KHR id; };
    std::deque<PendingDisplayFrame> pendingDisplayFrames;
    bool displayTimestampSupportChecked = false;
    bool displayTimestampSupported = false;
    bool displayTimestampsEnabled = false;
    bool displayMetricSourceActive = false;
    std::atomic<uint64_t> displayPresentSamples{0};
    std::mutex frameRateMutex;
    float hintedFrameRate = 0.f;
    int64_t lastFrameRateHintNs = 0;
    explicit Window(ANativeWindow* value) : native(value) {
        ANativeWindow_acquire(native);
        sourceWidth = ANativeWindow_getWidth(native);
        sourceHeight = ANativeWindow_getHeight(native);
        width = requestedWidth.load(); height = requestedHeight.load();
        if ((ANativeWindow_getWidth(native) > ANativeWindow_getHeight(native)) != (width > height))
            std::swap(width, height);
    }
    ~Window() {
        if (displayMetricSourceActive) setVirtualFrameGenDisplayedSourceActive(false);
        virtual_blur::releaseDirectFrameGen(directFrameGen);
        ANativeWindow_release(native);
    }
    void apply() {
        if (width > 0 && height > 0 && geometry) geometry(native, width, height, 0);
        if (!setWindowFrameRate) return;
        const int multiplier = virtual_blur::frameGenMultiplier();
        const int64_t targetInterval = interval.load();
        // An uncapped/default game has no configured source cadence to multiply.
        // Keep the compositor hint reset in that case; never infer a 60 Hz target
        // from the panel or let a hint become an implicit generation limit.
        float target = multiplier > 1 && targetInterval > 0
            ? float(1000000000.0 / targetInterval) * multiplier
            : 0.f;
        const int64_t now = nowNs();
        std::lock_guard<std::mutex> lock(frameRateMutex);
        if (target == hintedFrameRate && (target == 0.f || now - lastFrameRateHintNs < 1000000000LL)) return;
        const int result = setWindowFrameRate(native, target, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT);
        lastFrameRateHintNs = now;
        if (result == 0) {
            if (target != hintedFrameRate)
                __android_log_print(ANDROID_LOG_INFO, "VirtualFrameGen", "Display rate hint %.1f Hz for x%d output", target, multiplier);
            hintedFrameRate = target;
        }
    }
};
using EglKey = std::pair<EGLDisplay, EGLSurface>;
std::mutex registry;
std::map<EglKey, std::shared_ptr<Window>> eglWindows;
std::map<EglKey, std::shared_ptr<Pacer>> eglPacers;
std::map<EglKey, EGLint> requestedSwapIntervals;
std::set<EglKey> uncappedEglSurfaces;
std::map<VkSurfaceKHR, std::shared_ptr<Window>> vkWindows;
std::map<VkQueue, std::shared_ptr<Pacer>> vkPacers;
std::shared_ptr<Window> findEgl(EGLDisplay display, EGLSurface surface) {
    std::lock_guard<std::mutex> lock(registry);
    auto found = eglWindows.find({display, surface});
    return found == eglWindows.end() ? nullptr : found->second;
}
bool hasEglExtension(const char* extensions, const char* target) {
    if (!extensions || !target || !*target) return false;
    const size_t length = std::strlen(target);
    const char* current = extensions;
    while ((current = std::strstr(current, target)) != nullptr) {
        const bool left = current == extensions || current[-1] == ' ';
        const bool right = current[length] == '\0' || current[length] == ' ';
        if (left && right) return true;
        current += length;
    }
    return false;
}
bool recordUniqueDisplayTimestamp(int64_t timestamp) {
    if (timestamp <= 0) return false;
    std::lock_guard<std::mutex> lock(displayTimestampMutex);
    if (!recentDisplayTimestampSet.insert(timestamp).second) return false;
    recentDisplayTimestamps.push_back(timestamp);
    constexpr size_t maximumRememberedTimestamps = 512;
    while (recentDisplayTimestamps.size() > maximumRememberedTimestamps) {
        recentDisplayTimestampSet.erase(recentDisplayTimestamps.front());
        recentDisplayTimestamps.pop_front();
    }
    return true;
}
void disableEglDisplayMetric(const std::shared_ptr<Window>& window, EGLDisplay display, EGLSurface surface) {
    if (!window) return;
    if (window->displayMetricSourceActive) {
        window->displayMetricSourceActive = false;
        setVirtualFrameGenDisplayedSourceActive(false);
    }
    window->pendingDisplayFrames.clear();
    if (window->displayTimestampsEnabled && surfaceAttribEgl) {
        surfaceAttribEgl(display, surface, EGL_TIMESTAMPS_ANDROID, EGL_FALSE);
        window->displayTimestampsEnabled = false;
    }
}
bool enableEglDisplayMetric(const std::shared_ptr<Window>& window, EGLDisplay display, EGLSurface surface) {
    if (!window || !fpsOverlayEnabled.load()) return false;
    if (!window->displayTimestampSupportChecked) {
        window->displayTimestampSupportChecked = true;
        const char* extensions = queryStringEgl ? queryStringEgl(display, EGL_EXTENSIONS) : nullptr;
        window->displayTimestampSupported =
            hasEglExtension(extensions, "EGL_ANDROID_get_frame_timestamps") &&
            getNextFrameIdAndroid && getFrameTimestampsAndroid &&
            getFrameTimestampSupportedAndroid && surfaceAttribEgl &&
            getFrameTimestampSupportedAndroid(display, surface, EGL_DISPLAY_PRESENT_TIME_ANDROID) == EGL_TRUE;
        if (!window->displayTimestampSupported) {
            __android_log_print(ANDROID_LOG_INFO, "VirtualFrameGenMetrics",
                "EGL display FPS unavailable: EGL_ANDROID_get_frame_timestamps or display-present timestamp unsupported");
        }
    }
    if (!window->displayTimestampSupported) return false;
    if (!window->displayTimestampsEnabled) {
        if (surfaceAttribEgl(display, surface, EGL_TIMESTAMPS_ANDROID, EGL_TRUE) != EGL_TRUE) {
            window->displayTimestampSupported = false;
            __android_log_print(ANDROID_LOG_WARN, "VirtualFrameGenMetrics",
                "EGL display FPS unavailable: enabling frame timestamps failed (eglError=0x%x)", eglGetError());
            return false;
        }
        window->displayTimestampsEnabled = true;
    }
    if (!window->displayMetricSourceActive) {
        window->displayMetricSourceActive = true;
        setVirtualFrameGenDisplayedSourceActive(true);
        __android_log_print(ANDROID_LOG_INFO, "VirtualFrameGenMetrics",
            "EGL display-present timestamps active for In-Game GLES surface");
    }
    return true;
}
template<class Call>
EGLBoolean swapWithDisplayMetric(const std::shared_ptr<Window>& window, EGLDisplay display,
                                 EGLSurface surface, Call call) {
    EGLuint64KHR frameId = 0;
    const bool haveFrameId = window && window->displayTimestampsEnabled &&
        getNextFrameIdAndroid && getNextFrameIdAndroid(display, surface, &frameId) == EGL_TRUE;
    const EGLBoolean result = call();
    if (!result || !haveFrameId || !window->displayMetricSourceActive) return result;

    window->pendingDisplayFrames.push_back({frameId});
    constexpr size_t maximumPendingFrames = 96;
    if (window->pendingDisplayFrames.size() > maximumPendingFrames)
        window->pendingDisplayFrames.pop_front();

    // Poll a small bounded number of older submissions. EGL reports PENDING
    // until presentation completes and INVALID when the compositor dropped it.
    // Never wait for the timestamp on the game's rendering thread.
    unsigned queried = 0;
    for (auto it = window->pendingDisplayFrames.begin();
         it != window->pendingDisplayFrames.end() && queried < 2;) {
        EGLnsecsANDROID presentTime = EGL_TIMESTAMP_PENDING_ANDROID;
        const EGLint presentTimestamp = EGL_DISPLAY_PRESENT_TIME_ANDROID;
        const EGLBoolean queriedTimestamp = getFrameTimestampsAndroid(
            display, surface, it->id, 1, &presentTimestamp, &presentTime);
        ++queried;
        if (queriedTimestamp != EGL_TRUE || presentTime != EGL_TIMESTAMP_PENDING_ANDROID) {
            if (queriedTimestamp == EGL_TRUE && recordUniqueDisplayTimestamp(presentTime)) {
                displayedPresents.fetch_add(1, std::memory_order_relaxed);
                window->displayPresentSamples.fetch_add(1, std::memory_order_relaxed);
            }
            it = window->pendingDisplayFrames.erase(it);
        } else {
            ++it;
        }
    }
    publishFpsIfDue();
    return result;
}
void applyEglSwapInterval(EGLDisplay display, EGLSurface surface, bool force = false) {
    if (!swapIntervalEgl || surface == EGL_NO_SURFACE || !findEgl(display, surface)) return;
    EglKey key{display, surface};
    bool uncapped = bypassVsync.load() || virtual_blur::frameGenEnabled();
    EGLint requested = 1;
    {
        std::lock_guard<std::mutex> lock(registry);
        auto found = requestedSwapIntervals.find(key);
        if (found != requestedSwapIntervals.end()) requested = found->second;
        bool wasUncapped = uncappedEglSurfaces.count(key) != 0;
        if ((!force && uncapped == wasUncapped) || (force && !uncapped && !wasUncapped)) return;
    }
    EGLBoolean result = swapIntervalEgl(display, uncapped ? 0 : requested);
    if (result == EGL_TRUE) {
        std::lock_guard<std::mutex> lock(registry);
        if (uncapped) uncappedEglSurfaces.insert(key);
        else uncappedEglSurfaces.erase(key);
        if (uncapped && !swapIntervalLogged.exchange(true))
            __android_log_print(ANDROID_LOG_INFO, "VirtualRender", "EGL swap interval 0 requested for FPS target; driver and game pacing can still limit submissions");
    } else {
        static std::atomic<bool> warned{false};
        if (!warned.exchange(true)) __android_log_print(ANDROID_LOG_WARN, "VirtualRender", "EGL swap interval change rejected; output may remain display paced");
    }
}
EGLBoolean selectedEglSwapInterval(EGLDisplay display, EGLint requested) {
    if (!swapIntervalEgl) return EGL_FALSE;
    EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
    bool tracked = surface != EGL_NO_SURFACE && bool(findEgl(display, surface));
    EglKey key{display, surface};
    if (tracked) { std::lock_guard<std::mutex> lock(registry); requestedSwapIntervals[key] = requested; }
    bool uncapped = tracked && (bypassVsync.load() || virtual_blur::frameGenEnabled());
    EGLBoolean result = swapIntervalEgl(display, uncapped ? 0 : requested);
    if (tracked && result == EGL_TRUE) {
        std::lock_guard<std::mutex> lock(registry);
        if (uncapped) uncappedEglSurfaces.insert(key);
        else uncappedEglSurfaces.erase(key);
        if (uncapped && !swapIntervalLogged.exchange(true))
            __android_log_print(ANDROID_LOG_INFO, "VirtualRender", "EGL swap interval 0 requested for FPS target; driver and game pacing can still limit submissions");
    }
    return result;
}
EGLBoolean madeCurrentEgl(EGLDisplay display, EGLSurface draw, EGLSurface read, EGLContext context) {
    EGLBoolean result = makeCurrentEgl(display, draw, read, context);
    if (result == EGL_TRUE && context != EGL_NO_CONTEXT &&
        (bypassVsync.load() || virtual_blur::frameGenEnabled())) {
        applyEglSwapInterval(display, draw, true);
    }
    return result;
}
std::shared_ptr<Window> findVk(VkSurfaceKHR surface) {
    std::lock_guard<std::mutex> lock(registry);
    auto found = vkWindows.find(surface);
    return found == vkWindows.end() ? nullptr : found->second;
}
bool rasterSize(rgt::RasterSize& size) {
    if (!currentDisplay || !currentSurface) return false;
    auto window = findEgl(currentDisplay(), currentSurface(EGL_DRAW));
    if (!window || window->width <= 0) return false;
    size = {window->sourceWidth, window->sourceHeight, window->width, window->height};
    return true;
}
void viewport(GLint x, GLint y, GLsizei w, GLsizei h) { if (viewportGl) { if(internalRendering)viewportGl(x,y,w,h);else raster.viewport(x, y, w, h); } }
void scissor(GLint x, GLint y, GLsizei w, GLsizei h) { if (scissorGl) { if(internalRendering)scissorGl(x,y,w,h);else raster.scissor(x, y, w, h); } }
void bindFramebuffer(GLenum target, GLuint name) { if (bindGl) { if(internalRendering)bindGl(target,name);else raster.bind(target, name); } }
EGLBoolean contextDestroyed(EGLDisplay display, EGLContext context) {
    virtual_blur::releaseContext(context);
    EGLBoolean result = destroyContext(display, context);
    if (result) raster.forget(context);
    return result;
}
EGLBoolean queriedEgl(EGLDisplay d,EGLSurface s,EGLint attribute,EGLint* value){
    EGLBoolean result=queryEgl(d,s,attribute,value);
    if(result&&value&&attribute==EGL_BUFFER_AGE_EXT&&virtual_blur::enabled())*value=0;
    return result;
}
int32_t changedGeometry(ANativeWindow* window, int32_t width, int32_t height, int32_t format) {
    std::lock_guard<std::mutex> lock(registry);
    for (const auto& entry : eglWindows) {
        const auto& tracked = entry.second;
        if (tracked->native == window && tracked->width > 0)
            return geometry(window, tracked->width, tracked->height, format);
    }
    for (const auto& entry : vkWindows) {
        const auto& tracked = entry.second;
        if (tracked->native == window && tracked->width > 0)
            return geometry(window, tracked->width, tracked->height, format);
    }
    return geometry(window, width, height, format);
}
template<class Call> EGLSurface created(EGLDisplay display, EGLConfig config, ANativeWindow* window, Call call) {
    if (!window) return call();
    auto tracked = std::make_shared<Window>(window);
    tracked->eglConfig = config;
    tracked->apply();
    EGLSurface surface = call();
    if (surface != EGL_NO_SURFACE) {
        tracked->apply();
        std::lock_guard<std::mutex> lock(registry);
        eglWindows[{display, surface}] = tracked;
        __android_log_print(ANDROID_LOG_INFO, "VirtualRender", "EGL window buffer requested=%dx%d", tracked->width, tracked->height);
    }
    return surface;
}
EGLSurface createdEgl(EGLDisplay d, EGLConfig c, EGLNativeWindowType w, const EGLint* a) {
    return created(d, c, w, [&] { return createEgl(d, c, w, a); });
}
EGLSurface createdPlatform(EGLDisplay d, EGLConfig c, void* w, const EGLAttrib* a) {
    return created(d, c, static_cast<ANativeWindow*>(w), [&] { return createPlatform(d, c, w, a); });
}
EGLSurface createdPlatformExt(EGLDisplay d, EGLConfig c, void* w, const EGLint* a) {
    return created(d, c, static_cast<ANativeWindow*>(w), [&] { return createPlatformExt(d, c, w, a); });
}
EGLBoolean destroyedEgl(EGLDisplay d, EGLSurface s) {
    virtual_blur::releaseSurface(d,s);
    auto window = findEgl(d,s);
    disableEglDisplayMetric(window,d,s);
    if(window) virtual_blur::releaseDirectFrameGen(window->directFrameGen);
    EGLBoolean result = destroyEgl(d, s);
    if (result) { std::lock_guard<std::mutex> lock(registry); eglWindows.erase({d, s}); eglPacers.erase({d, s}); requestedSwapIntervals.erase({d, s}); uncappedEglSurfaces.erase({d, s}); }
    return result;
}
thread_local int swapDepth = 0;
template<class Call> EGLBoolean swapped(EGLDisplay d, EGLSurface s, Call call) {
    const int64_t started = nowNs();
    int64_t preparedNs = 0, pacedNs = 0, firstSwapNs = 0, extraDrawsNs = 0, extraSwapsNs = 0;
    ++swapDepth;
    if (swapDepth == 1) refreshLiveConfig();
    auto window = findEgl(d, s);
    std::shared_ptr<Pacer> fallbackPacer;
    Pacer* outputPacer = nullptr;
    if (swapDepth == 1 && s != EGL_NO_SURFACE) {
        if (window) {
            window->apply();
            outputPacer = &window->pacer;
        } else {
            {
                std::lock_guard<std::mutex> lock(registry);
                auto &entry = eglPacers[{d, s}];
                if (!entry) entry = std::make_shared<Pacer>();
                fallbackPacer = entry;
            }
            outputPacer = fallbackPacer.get();
        }
    }
    if (swapDepth == 1 && window && !virtual_blur::frameGenEnabled() && window->directFrameGen)
        virtual_blur::releaseDirectFrameGen(window->directFrameGen);
    if(swapDepth==1&&virtual_blur::enabled()){
        internalRendering=true;
        virtual_blur::drawGles(d,s);
        internalRendering=false;
    }
    bool generated = false;
    uint64_t generatedSubmitted = 0;
    int multiplier = virtual_blur::frameGenMultiplier();
    auto decision = swapDepth == 1 && outputPacer
        ? outputPacer->decideGeneration(multiplier) : Pacer::GenerationDecision::None;
    if (swapDepth == 1 && window) {
        if (decision == Pacer::GenerationDecision::Direct) {
            disableEglDisplayMetric(window, d, s);
        } else if (!enableEglDisplayMetric(window, d, s)) {
            disableEglDisplayMetric(window, d, s);
        }
    }
    if (decision == Pacer::GenerationDecision::Direct && swapDepth == 1) {
        if (!window || window->eglConfig == EGL_NO_CONFIG_KHR) {
            if (outputPacer) outputPacer->directUnavailable("untracked native window or EGL config");
            decision = Pacer::GenerationDecision::InGame;
        } else {
            if (!window->directFrameGen) {
                EGLint width=0,height=0;
                eglQuerySurface(d,s,EGL_WIDTH,&width);eglQuerySurface(d,s,EGL_HEIGHT,&height);
                window->directFrameGen=virtual_blur::createDirectFrameGen(
                    d,window->eglConfig,eglGetCurrentContext(),window->native,width,height,
                    physicalMaxRefreshRate.load());
            }
            if (!window->directFrameGen || virtual_blur::directFrameGenFailed(window->directFrameGen)) {
                virtual_blur::releaseDirectFrameGen(window->directFrameGen);
                if (outputPacer) outputPacer->directUnavailable("SurfaceControl or shared-GPU resources unavailable");
                decision = Pacer::GenerationDecision::InGame;
            } else {
                // Direct Display follows the game's own swap cadence. The requested FPS
                // interval belongs to the source/backend selection and generated-output
                // scheduling; waiting here would make the independent backend throttle the
                // game before it captures each source frame.
                internalRendering=true;
                virtual_blur::captureDirectFrameGen(window->directFrameGen,d,s);
                internalRendering=false;
                const int64_t began=nowNs();EGLBoolean result=swapWithDisplayMetric(window,d,s,call);firstSwapNs=nowNs()-began;
                if(result)recordFps(false);
                --swapDepth;
                return result;
            }
        }
    }
    if (swapDepth == 1 && window && decision == Pacer::GenerationDecision::InGame &&
        fpsOverlayEnabled.load() && !window->displayMetricSourceActive)
        enableEglDisplayMetric(window, d, s);
    if (decision == Pacer::GenerationDecision::InGame) {
        const int64_t began = nowNs();
        internalRendering = true;
        generated = virtual_blur::prepareFrameGenGles(d, s);
        internalRendering = false;
        preparedNs = nowNs() - began;
    }
    if (outputPacer) {
        const int64_t began = nowNs();
        // Limit native game frames once; generated frames do not consume this budget.
        outputPacer->wait();
        pacedNs = nowNs() - began;
        applyEglSwapInterval(d, s);
    }
    const int64_t firstBegan = nowNs();
    EGLBoolean result = swapWithDisplayMetric(window,d,s,call);
    firstSwapNs = nowNs() - firstBegan;
    if (generated && result) { recordFps(true); ++generatedSubmitted; }
    if (generated && result) {
        for (int index = 2; index <= multiplier && result; ++index) {
            const int64_t drawBegan = nowNs();
            internalRendering = true;
            if (index == multiplier) virtual_blur::finishFrameGenGles(d, s);
            else virtual_blur::drawFrameGenGles(s, float(index) / float(multiplier));
            internalRendering = false;
            extraDrawsNs += nowNs() - drawBegan;
            const int64_t began = nowNs();
            result = swapWithDisplayMetric(window,d,s,call);
            extraSwapsNs += nowNs() - began;
            if (result) {
                recordFps(index != multiplier);
                if (index != multiplier) ++generatedSubmitted;
            }
        }
    } else if (swapDepth == 1 && result) {
        recordFps(false);
    }
    if (virtual_blur::frameGenEnabled() && swapDepth == 1) {
        static thread_local FrameGenTiming timing;
        timing.record(started, preparedNs, pacedNs, firstSwapNs, extraDrawsNs, extraSwapsNs,
                      nowNs(), bool(window), false, generatedSubmitted,
                      window ? window->displayPresentSamples.exchange(0, std::memory_order_relaxed) : 0,
                      window && window->displayMetricSourceActive);
    }
    --swapDepth;
    return result;
}
EGLBoolean swappedEgl(EGLDisplay d, EGLSurface s) {
    return swapped(d, s, [&] { return swapEgl(d, s); });
}
EGLBoolean damagedKhr(EGLDisplay d, EGLSurface s, const EGLint* rects, EGLint count) {
    auto window = findEgl(d, s);
    EGLint full[4] = {0, 0, window ? window->width : 0, window ? window->height : 0};
    if(virtual_blur::enabled()||virtual_blur::frameGenEnabled()){eglQuerySurface(d,s,EGL_WIDTH,&full[2]);eglQuerySurface(d,s,EGL_HEIGHT,&full[3]);}
    return swapped(d, s, [&] { return swapDamageKhr(d, s, full[2] ? full : rects, full[2] ? 1 : count); });
}
EGLBoolean damagedExt(EGLDisplay d, EGLSurface s, const EGLint* rects, EGLint count) {
    auto window = findEgl(d, s);
    EGLint full[4] = {0, 0, window ? window->width : 0, window ? window->height : 0};
    if(virtual_blur::enabled()||virtual_blur::frameGenEnabled()){eglQuerySurface(d,s,EGL_WIDTH,&full[2]);eglQuerySurface(d,s,EGL_HEIGHT,&full[3]);}
    return swapped(d, s, [&] { return swapDamageExt(d, s, full[2] ? full : rects, full[2] ? 1 : count); });
}
VkResult createdVk(VkInstance instance, const VkAndroidSurfaceCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSurfaceKHR* surface) {
    auto window = info && info->window ? std::make_shared<Window>(info->window) : nullptr;
    if (window) window->apply();
    VkResult result = createVk(instance, info, allocator, surface);
    if (result == VK_SUCCESS && window && surface) {
        window->apply();
        std::lock_guard<std::mutex> lock(registry);
        vkWindows[*surface] = window;
    }
    return result;
}
void destroyedVk(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks* allocator) {
    destroyVk(instance, surface, allocator);
    std::lock_guard<std::mutex> lock(registry);
    vkWindows.erase(surface);
}
VkResult queriedVk(VkPhysicalDevice device, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR* out) {
    auto window = findVk(surface);
    if (window) window->apply();
    return capsVk(device, surface, out);
}
VkResult queried2Vk(VkPhysicalDevice device, const VkPhysicalDeviceSurfaceInfo2KHR* info, VkSurfaceCapabilities2KHR* out) {
    auto window = info ? findVk(info->surface) : nullptr;
    if (window) window->apply();
    return caps2Vk(device, info, out);
}
VkResult swapchainCreated(VkDevice device, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSwapchainKHR* out) {
    // Never rewrite an app's swapchain extent after it has allocated matching render targets.
    // Geometry is applied before capabilities queries so the renderer chooses the actual size.
    VkResult result = virtual_blur::createSwapchain(device, info, allocator, out, swapchainVk);
    if (info) __android_log_print(ANDROID_LOG_INFO, "VirtualRender", "Vulkan swapchain actual=%ux%u result=%d", info->imageExtent.width, info->imageExtent.height, result);
    return result;
}
VkResult presentedVk(VkQueue queue, const VkPresentInfoKHR* info) {
    refreshLiveConfig();
    std::shared_ptr<Pacer> pacer;
    {
        std::lock_guard<std::mutex> lock(registry);
        auto& entry = vkPacers[queue];
        if (!entry) entry = std::make_shared<Pacer>();
        pacer = entry;
    }
    pacer->wait();
    VkResult result = virtual_blur::present(queue, info, presentVk);
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) recordFps(false);
    return result;
}
template<class Function> void hook(void* lib, const char* name, void* replacement, Function& original) {
    void* symbol = lib ? dlsym(lib, name) : nullptr;
    if (!symbol) return;
    int result = DobbyHook(symbol, replacement, reinterpret_cast<void**>(&original));
    if (result) original = nullptr;
    __android_log_print(result ? ANDROID_LOG_WARN : ANDROID_LOG_INFO, "VirtualRender", "Hook %s result=%d", name, result);
}
}

void* virtualScreenProc(const char* name, void* resolved) {
    if (!resolved || !name || !installed) return resolved;
#define RESOLVE(symbol, original, replacement) \
    if (std::strcmp(name, symbol) == 0) { \
        /* Extension entry points may only exist through the driver's resolver. */ \
        if (!original) original = reinterpret_cast<decltype(original)>(resolved); \
        return reinterpret_cast<void*>(replacement); \
    }
    RESOLVE("eglCreateWindowSurface", createEgl, createdEgl);
    RESOLVE("eglCreatePlatformWindowSurface", createPlatform, createdPlatform);
    RESOLVE("eglCreatePlatformWindowSurfaceEXT", createPlatformExt, createdPlatformExt);
    RESOLVE("eglSwapBuffers", swapEgl, swappedEgl);
    RESOLVE("eglSwapBuffersWithDamageKHR", swapDamageKhr, damagedKhr);
    RESOLVE("eglSwapBuffersWithDamageEXT", swapDamageExt, damagedExt);
    RESOLVE("eglDestroySurface", destroyEgl, destroyedEgl);
    RESOLVE("eglDestroyContext", destroyContext, contextDestroyed);
    RESOLVE("eglMakeCurrent", makeCurrentEgl, madeCurrentEgl);
    RESOLVE("eglSwapInterval", swapIntervalEgl, selectedEglSwapInterval);
    RESOLVE("eglQuerySurface", queryEgl, queriedEgl);
    if (requestedWidth.load() > 0) {
        RESOLVE("glViewport", viewportGl, viewport);
        RESOLVE("glScissor", scissorGl, scissor);
        RESOLVE("glBindFramebuffer", bindGl, bindFramebuffer);
    }
    RESOLVE("vkCreateAndroidSurfaceKHR", createVk, createdVk);
    RESOLVE("vkDestroySurfaceKHR", destroyVk, destroyedVk);
    RESOLVE("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", capsVk, queriedVk);
    RESOLVE("vkGetPhysicalDeviceSurfaceCapabilities2KHR", caps2Vk, queried2Vk);
    RESOLVE("vkCreateSwapchainKHR", swapchainVk, swapchainCreated);
    RESOLVE("vkQueuePresentKHR", presentVk, presentedVk);
#undef RESOLVE
    return virtual_blur::routeVulkan(name,resolved);
}

void recordVirtualFrameGenMetrics(uint64_t generatedSubmitted, uint64_t displayed) {
    if ((!generatedSubmitted && !displayed) || !fpsOverlayEnabled.load() || liveConfigPath.empty()) return;
    generatedPresents.fetch_add(generatedSubmitted);
    displayedPresents.fetch_add(displayed);
    publishFpsIfDue();
}

void setVirtualFrameGenDisplayedSourceActive(bool active) {
    if (active) {
        displayedMetricSources.fetch_add(1);
    } else {
        uint32_t sources = displayedMetricSources.load();
        while (sources > 0 && !displayedMetricSources.compare_exchange_weak(sources, sources - 1)) {}
    }
    publishFpsIfDue();
}

extern "C" JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualDisplayMaxRefreshRate(JNIEnv*, jclass, jfloat fps) {
    physicalMaxRefreshRate = std::isfinite(fps) && fps > 0.f && fps <= 1000.f ? fps : 0.f;
}

extern "C" JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualScreen(JNIEnv*, jclass, jint width, jint height, jfloat fps) {
    requestedWidth = width > 0 && width <= 16384 && height > 0 && height <= 16384 ? width : 0;
    requestedHeight = requestedWidth ? height : 0;
    interval = std::isfinite(fps) && fps > 0 && fps <= 1000 ? int64_t(std::ceil(1000000000.0 / fps)) : 0;
    bypassVsync = false;
    nextLiveConfigCheckNs = 0;
    refreshLiveConfig();
    if(requestedWidth||interval)installVirtualPresentationHooks();
}

extern "C" JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualLiveConfig(JNIEnv* env, jclass, jstring path) {
    const char* value = env->GetStringUTFChars(path, nullptr);
    liveConfigPath = value ? value : "";
    if (value) env->ReleaseStringUTFChars(path, value);
    nextLiveConfigCheckNs = 0;
    refreshLiveConfig();
    installVirtualPresentationHooks();
}

void installVirtualPresentationHooks() {
    if(installed)return;
    installed = true;
    void* android = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    hook(android, "ANativeWindow_setBuffersGeometry", reinterpret_cast<void*>(changedGeometry), geometry);
    setWindowFrameRate = android ? reinterpret_cast<SetWindowFrameRate>(dlsym(android, "ANativeWindow_setFrameRate")) : nullptr;
    void* egl = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
    queryStringEgl = reinterpret_cast<decltype(queryStringEgl)>(dlsym(egl, "eglQueryString"));
    surfaceAttribEgl = reinterpret_cast<decltype(surfaceAttribEgl)>(dlsym(egl, "eglSurfaceAttrib"));
    auto getProcAddress = reinterpret_cast<decltype(&eglGetProcAddress)>(dlsym(egl, "eglGetProcAddress"));
    if (getProcAddress) {
        getNextFrameIdAndroid = reinterpret_cast<PFNEGLGETNEXTFRAMEIDANDROIDPROC>(
            getProcAddress("eglGetNextFrameIdANDROID"));
        getFrameTimestampsAndroid = reinterpret_cast<PFNEGLGETFRAMETIMESTAMPSANDROIDPROC>(
            getProcAddress("eglGetFrameTimestampsANDROID"));
        getFrameTimestampSupportedAndroid = reinterpret_cast<PFNEGLGETFRAMETIMESTAMPSUPPORTEDANDROIDPROC>(
            getProcAddress("eglGetFrameTimestampSupportedANDROID"));
    }
    hook(egl, "eglCreateWindowSurface", reinterpret_cast<void*>(createdEgl), createEgl);
    hook(egl, "eglCreatePlatformWindowSurface", reinterpret_cast<void*>(createdPlatform), createPlatform);
    hook(egl, "eglCreatePlatformWindowSurfaceEXT", reinterpret_cast<void*>(createdPlatformExt), createPlatformExt);
    hook(egl, "eglDestroySurface", reinterpret_cast<void*>(destroyedEgl), destroyEgl);
    hook(egl, "eglDestroyContext", reinterpret_cast<void*>(contextDestroyed), destroyContext);
    hook(egl, "eglMakeCurrent", reinterpret_cast<void*>(madeCurrentEgl), makeCurrentEgl);
    hook(egl, "eglSwapInterval", reinterpret_cast<void*>(selectedEglSwapInterval), swapIntervalEgl);
    hook(egl, "eglQuerySurface", reinterpret_cast<void*>(queriedEgl), queryEgl);
    hook(egl, "eglSwapBuffers", reinterpret_cast<void*>(swappedEgl), swapEgl);
    hook(egl, "eglSwapBuffersWithDamageKHR", reinterpret_cast<void*>(damagedKhr), swapDamageKhr);
    if (dlsym(egl, "eglSwapBuffersWithDamageEXT") == dlsym(egl, "eglSwapBuffersWithDamageKHR")) swapDamageExt = swapDamageKhr;
    else hook(egl, "eglSwapBuffersWithDamageEXT", reinterpret_cast<void*>(damagedExt), swapDamageExt);
    if (requestedWidth.load() > 0) {
        void* gl = dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL);
        raster.currentContext = reinterpret_cast<decltype(raster.currentContext)>(dlsym(egl, "eglGetCurrentContext"));
        currentDisplay = reinterpret_cast<decltype(currentDisplay)>(dlsym(egl, "eglGetCurrentDisplay"));
        currentSurface = reinterpret_cast<decltype(currentSurface)>(dlsym(egl, "eglGetCurrentSurface"));
        raster.getInteger = reinterpret_cast<decltype(raster.getInteger)>(dlsym(gl, "glGetIntegerv"));
        raster.size = rasterSize;
        raster.viewportOriginal = [](GLint x, GLint y, GLsizei w, GLsizei h) { if (viewportGl) viewportGl(x, y, w, h); };
        raster.scissorOriginal = [](GLint x, GLint y, GLsizei w, GLsizei h) { if (scissorGl) scissorGl(x, y, w, h); };
        raster.bindOriginal = [](GLenum target, GLuint name) { if (bindGl) bindGl(target, name); };
        hook(gl, "glViewport", reinterpret_cast<void*>(viewport), viewportGl);
        hook(gl, "glScissor", reinterpret_cast<void*>(scissor), scissorGl);
        hook(gl, "glBindFramebuffer", reinterpret_cast<void*>(bindFramebuffer), bindGl);
        // libandroid_runtime binds common GL symbols from GLES1 as well as GLES2/3.
        void* gl1 = dlopen("libGLESv1_CM.so", RTLD_NOW | RTLD_LOCAL);
        void* gl3 = dlopen("libGLESv3.so", RTLD_NOW | RTLD_LOCAL);
        hook(gl1, "glViewport", reinterpret_cast<void*>(viewport), viewportGl1);
        hook(gl1, "glScissor", reinterpret_cast<void*>(scissor), scissorGl1);
        hook(gl3, "glViewport", reinterpret_cast<void*>(viewport), viewportGl3);
        hook(gl3, "glScissor", reinterpret_cast<void*>(scissor), scissorGl3);
        hook(gl3, "glBindFramebuffer", reinterpret_cast<void*>(bindFramebuffer), bindGl3);
    }
#if defined(__aarch64__)
    // Vulkan exports can be adjacent short dispatch stubs. Enable near branches
    // only after libandroid/GLES hooks, so their trampolines cannot occupy the
    // ART JIT cache's neighboring guard page on devices such as the PJD110.
    dobby_enable_near_branch_trampoline();
#endif
    void* vk = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    hook(vk, "vkCreateAndroidSurfaceKHR", reinterpret_cast<void*>(createdVk), createVk);
    hook(vk, "vkDestroySurfaceKHR", reinterpret_cast<void*>(destroyedVk), destroyVk);
    hook(vk, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR", reinterpret_cast<void*>(queriedVk), capsVk);
    hook(vk, "vkGetPhysicalDeviceSurfaceCapabilities2KHR", reinterpret_cast<void*>(queried2Vk), caps2Vk);
    hook(vk, "vkCreateSwapchainKHR", reinterpret_cast<void*>(swapchainCreated), swapchainVk);
    hook(vk, "vkQueuePresentKHR", reinterpret_cast<void*>(presentedVk), presentVk);
    installVirtualGraphicsResolvers();
    __android_log_print(ANDROID_LOG_INFO, "VirtualRender", "Presentation hooks enabled resolution=%dx%d", requestedWidth.load(), requestedHeight.load());
}
