#include "VirtualScreen.h"
#include "Engine.h"
#include "LowLatency.h"
#include "VirtualTexture.h"
#include "VirtualMsaa.h"
#include "SceneTap/SceneTap.h"
#include "SceneTap/SceneTapVulkan.h"
#include "GlesRaster.h"
#include "MotionBlur/MotionBlur.h"
#include "MotionBlur/FrameRateLimits.h"
#include "FrameGenV2/FrameGenV2.h"
#include "FrameGenV2/Switches.h"
#include "Hook.h"
#include "RenderTap/RenderTap.h"
#include <android/log.h>
#include <android/native_window.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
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
#include <vector>
#include <mutex>
#include <time.h>
#include <fstream>
#include <sstream>
#include <string>
#include <cstdlib>
#include <cstdio>
#include <unistd.h>
#include <sys/prctl.h>
#include <link.h>
#include <thread>
#include <cctype>
#include <android/input.h>

namespace {
std::atomic<int> requestedWidth{0}, requestedHeight{0};
std::atomic<bool> androidUiReduced{true};
// The real display size, 0 until known. A game surface whose own size is the
// reduced one (a SurfaceView given that fixed size by Java VirtualScreen, or
// by the game) is stretched over the screen by the compositor: its source,
// for the upscaler and for viewports in screen pixels, is the screen size.
std::atomic<int> realDisplayWidth{0}, realDisplayHeight{0};
std::atomic<int> upscalerMode{virtual_blur::UpscaleOff};
std::atomic<bool> lowLatency{false};
std::atomic<int64_t> interval{0};
std::atomic<float> physicalMaxRefreshRate{0.f};
std::atomic<float> configuredDisplayRate{0.f};
std::atomic<bool> bypassVsync{false};
std::string liveConfigPath;
std::atomic<int64_t> nextLiveConfigCheckNs{0};
std::atomic<bool> swapIntervalLogged{false};
std::atomic<bool> fpsOverlayEnabled{false};
std::atomic<uint64_t> nativePresents{0}, generatedPresents{0};
std::atomic<uint64_t> displayedPresents{0};
std::atomic<uint32_t> displayedMetricSources{0};
std::mutex displayTimestampMutex;
std::deque<int64_t> recentDisplayTimestamps;
std::unordered_set<int64_t> recentDisplayTimestampSet;
std::atomic<int64_t> lastFpsPublishNs{0};
rgt::engine::FpsPublisher fpsPublisher = nullptr;
int64_t nowNs();
void publishFpsIfDue() {
    if (!fpsOverlayEnabled.load() || (liveConfigPath.empty() && !fpsPublisher)) return;
    int64_t now = nowNs(), last = lastFpsPublishNs.load();
    if (!last) { lastFpsPublishNs.compare_exchange_strong(last, now); return; }
    if (now - last < 1000000000LL || !lastFpsPublishNs.compare_exchange_strong(last, now)) return;
    double seconds = double(now - last) / 1000000000.0;
    const uint64_t nativeCount = nativePresents.exchange(0);
    int native = int(std::lround(nativeCount / seconds));
    const int frameTenths = nativeCount > 0 ? int(std::lround(seconds * 10000.0 / double(nativeCount))) : 0;
    int extra = int(std::lround(generatedPresents.exchange(0) / seconds));
    const int displayed = displayedMetricSources.load() > 0
        ? int(std::lround(displayedPresents.exchange(0) / seconds)) : -1;
    if (displayed < 0) displayedPresents = 0;
    if (fpsPublisher) { fpsPublisher(native, extra, displayed, frameTenths); return; }
    std::string path = liveConfigPath + ".fps." + std::to_string(getpid());
    std::string temporary = path + ".tmp";
    { std::ofstream output(temporary, std::ios::trunc); if (!output) return; output << native << ' ' << extra << ' ' << frameTenths << ' ' << displayed << '\n'; }
    std::rename(temporary.c_str(), path.c_str());
}
// Frames the game presented, for the diagnostics' frame watchdog.
std::atomic<int64_t> presentedFrameCount{0};
void recordFps(bool generated) {
    if (!generated) presentedFrameCount.fetch_add(1, std::memory_order_relaxed);
    if (!fpsOverlayEnabled.load() || (liveConfigPath.empty() && !fpsPublisher)) return;
    (generated ? generatedPresents : nativePresents).fetch_add(1);
    publishFpsIfDue();
}
void recordGeneratedFrame() { recordFps(true); }
// Frame generation's output, real and generated frames alike: frame blending
// first (the frames merged into each refresh), then motion blur, timed by
// when each frame is shown. The presenter has already corrected the colors.
// Its surface is never multisampled.
void presenterEffects(EGLDisplay display, EGLSurface surface, int64_t intervalNs) {
    virtual_blur::drawFrameBlendGles(display, surface, false, intervalNs);
    virtual_blur::drawGles(display, surface, intervalNs);
}
void presenterEffectsRelease(EGLDisplay display, EGLSurface surface, EGLContext context) {
    virtual_blur::releaseSurface(display, surface);
    virtual_blur::releaseContext(context);
}
void setDisplayedSourceActive(bool active) {
    if (active) {
        displayedMetricSources.fetch_add(1);
    } else {
        uint32_t sources = displayedMetricSources.load();
        while (sources > 0 && !displayedMetricSources.compare_exchange_weak(sources, sources - 1)) {}
    }
    publishFpsIfDue();
}
float displayCeilingHz() {
    return virtual_blur::displayCeiling(configuredDisplayRate.load(), physicalMaxRefreshRate.load());
}
// Values of VIRTUAL_UPSCALER, as written by the app (core/Upscaler.kt).
int parseUpscalerMode(const std::string& value) {
    if (value == "SGSR") return virtual_blur::UpscaleSgsr;
    if (value == "SGSR Quality") return virtual_blur::UpscaleSgsrQuality;
    if (value == "Nearest") return virtual_blur::UpscaleNearest;
    return virtual_blur::UpscaleOff;
}
void applyConfig(std::istream& input) {
    std::string line; int upscaler = virtual_blur::UpscaleOff; float fps = 0.f, screenHz = 0.f; bool maxFps = false, blur = false, frameGen = false, showFps = false, reportFps = false, unlockFps = false; int frameGenLevel = 2;
    // Real + generated frames a second: 0 (or absent) = the default 120,
    // "max" = no cap.
    float frameGenCap = 120.f;
    // Frame generation mode: quality (or absent, or a retired mode), gamefirst.
    int frameGenMode = 0;
    bool hardwareMotion = false, forceGeneration = false, guessAhead = false;
    int frameGenScale = 100;
    auto options = virtual_blur::settings();
    // VIRTUAL_ANTI_ALIASING wins; before it, VIRTUAL_FXAA=true meant FXAA.
    int antiAliasing = -1; bool legacyFxaa = false; int smaaQuality = 2;
    float fxaaStrength = 0.75f, fxaaPrecision = 0.5f;
    bool frameBlend = false; float frameBlendShutter = 1.f;
    bool holdGame = false;
    while (std::getline(input, line)) {
        auto split = line.find('='); if (split == std::string::npos) continue;
        auto key = line.substr(0, split), value = line.substr(split + 1);
        if (key == "SCREEN_FPS" || key == "GAME_FPS") {
            char* end = nullptr;
            const auto parsed = std::strtof(value.c_str(), &end);
            const float rate = end != value.c_str() && *end == '\0' ? virtual_blur::validFrameRate(parsed) : 0.f;
            if (key == "SCREEN_FPS") {
                screenHz = rate;
                maxFps = value == "Max" || value == "max";
            } else fps = rate;
        }
        else if (key == "VIRTUAL_MOTION_BLUR") blur = value == "true";
        else if (key == "VIRTUAL_FRAMEGEN_X2") frameGen = value == "true";
        else if (key == "VIRTUAL_FRAMEGEN_LEVEL") {
            int level = std::atoi(value.c_str());
            frameGenLevel = level >= 1 ? std::min(level, fgv2::kMaxMultiplier) : 2;
        }
        else if (key == "VIRTUAL_FRAMEGEN_MODE")
            frameGenMode = value == "gamefirst" ? 1 : 0;
        else if (key == "VIRTUAL_FRAMEGEN_HW_MOTION") hardwareMotion = value == "true";
        else if (key == "VIRTUAL_FRAMEGEN_FORCE") forceGeneration = value == "true";
        else if (key == "VIRTUAL_FRAMEGEN_AHEAD") guessAhead = value == "true";
        else if (key == "VIRTUAL_FRAMEGEN_SCALE") {
            const int percent = std::atoi(value.c_str());
            frameGenScale = percent > 0 ? percent : 100;
        }
        else if (key == "VIRTUAL_FRAMEGEN_MAX_FPS") {
            if (value == "max" || value == "Max") frameGenCap = 0.f;
            else {
                const int cap = std::atoi(value.c_str());
                frameGenCap = cap > 0 ? float(std::clamp(cap, 30, 1000)) : 120.f;
            }
        }
        else if (key == "VIRTUAL_FPS_OVERLAY") showFps = value == "true";
        else if (key == "VIRTUAL_FPS_REPORT") reportFps = value == "true";
        else if (key == "VIRTUAL_UPSCALER") upscaler = parseUpscalerMode(value);
        else if (key == "VIRTUAL_LOW_LATENCY") holdGame = value == "true";
        else if (key == "VIRTUAL_UNLOCK_FPS") unlockFps = value == "true";
        else if (key == "VIRTUAL_MOTION_BLUR_DEBUG") options.debug = value == "true";
        else if (key == "VIRTUAL_MOTION_BLUR_LOG") options.log = value == "true";
        else if (key == "VIRTUAL_MOTION_BLUR_STRENGTH") options.strength = std::clamp(std::strtof(value.c_str(), nullptr), 0.f, 8.f);
        else if (key == "VIRTUAL_MOTION_BLUR_EXPOSURE_MS") options.exposureMs = std::clamp(std::strtof(value.c_str(), nullptr), 1.f, 50.f);
        else if (key == "VIRTUAL_MOTION_BLUR_HISTORY_SCALE") options.scale = std::clamp(std::atoi(value.c_str()), 1, 4);
        else if (key == "VIRTUAL_MOTION_BLUR_TIMEOUT_MS") options.timeoutMs = std::clamp(std::atoi(value.c_str()), 16, 250);
        else if (key == "VIRTUAL_MOTION_BLUR_MEMORY_MB") options.memoryMb = std::clamp(std::atoi(value.c_str()), 8, 128);
        else if (key == "VIRTUAL_COLOR_RED") options.colorRed = std::clamp(std::strtof(value.c_str(), nullptr) / 255.f, 0.f, 1.f);
        else if (key == "VIRTUAL_COLOR_GREEN") options.colorGreen = std::clamp(std::strtof(value.c_str(), nullptr) / 255.f, 0.f, 1.f);
        else if (key == "VIRTUAL_COLOR_BLUE") options.colorBlue = std::clamp(std::strtof(value.c_str(), nullptr) / 255.f, 0.f, 1.f);
        else if (key == "VIRTUAL_COLOR_SATURATION") options.colorSaturation = std::clamp(std::strtof(value.c_str(), nullptr) / 100.f, 0.f, 2.f);
        else if (key == "VIRTUAL_ANTI_ALIASING")
            antiAliasing = value == "FXAA" ? virtual_blur::AntiAliasFxaa : value == "SMAA" ? virtual_blur::AntiAliasSmaa : virtual_blur::AntiAliasOff;
        else if (key == "VIRTUAL_FXAA") legacyFxaa = value == "true";
        else if (key == "VIRTUAL_SMAA_QUALITY")
            smaaQuality = value == "Low" ? 0 : value == "Medium" ? 1 : value == "Ultra" ? 3 : 2;
        else if (key == "VIRTUAL_FXAA_STRENGTH") fxaaStrength = std::clamp(std::strtof(value.c_str(), nullptr) / 100.f, 0.f, 1.f);
        else if (key == "VIRTUAL_FXAA_PRECISION") fxaaPrecision = std::clamp(std::strtof(value.c_str(), nullptr) / 100.f, 0.f, 1.f);
        else if (key == "VIRTUAL_FRAME_BLENDING") frameBlend = value == "true";
        else if (key == "VIRTUAL_FRAME_BLENDING_SHUTTER")
            frameBlendShutter = std::clamp(std::strtof(value.c_str(), nullptr) / 100.f, 0.1f, 1.f);
    }
    // Absent keys mean the defaults, not the last values seen.
    options.antiAliasing = antiAliasing >= 0 ? antiAliasing : legacyFxaa ? virtual_blur::AntiAliasFxaa : virtual_blur::AntiAliasOff;
    options.fxaaStrength = fxaaStrength; options.fxaaPrecision = fxaaPrecision; options.smaaQuality = smaaQuality;
    interval = int64_t(virtual_blur::frameRatePeriod(fps));
    configuredDisplayRate = screenHz;
    // Frame blending merges frames down to the rate the display shows.
    options.frameBlend = frameBlend ? frameBlendShutter : 0.f;
    options.displayHz = displayCeilingHz();
    bypassVsync = maxFps || unlockFps;
    lowLatency = holdGame;
    // Windows pick up a new upscaler mode at their next swap.
    upscalerMode = upscaler;
    // The app's menu sets the second one while it is open, to show the figures itself.
    showFps = showFps || reportFps;
    if (!showFps && fpsOverlayEnabled.exchange(false)) {
        nativePresents = 0; generatedPresents = 0; displayedPresents = 0;
        lastFpsPublishNs = 0;
    } else if (showFps && !fpsOverlayEnabled.exchange(true)) {
        nativePresents = 0; generatedPresents = 0; displayedPresents = 0;
        lastFpsPublishNs = 0;
    }
    if (virtual_blur::enabled() != blur) virtual_blur::configure(blur);
    fgv2::configure(frameGen ? frameGenLevel : 1);
    fgv2::setPacing(displayCeilingHz(), interval.load());
    fgv2::setOutputCap(frameGenCap);
    fgv2::setMode(frameGenMode);
    fgv2::setHardwareMotion(hardwareMotion);
    fgv2::setForceGeneration(forceGeneration);
    fgv2::setGuessAhead(guessAhead);
    fgv2::setGeneratedScale(frameGenScale);
    fgv2::setFrameBlending(options.frameBlend);
    fgv2::setColorCorrection(options.colorRed, options.colorGreen, options.colorBlue, options.colorSaturation);
    const auto previous = virtual_blur::settings();
    if (previous.strength != options.strength || previous.exposureMs != options.exposureMs ||
        previous.scale != options.scale || previous.timeoutMs != options.timeoutMs ||
        previous.memoryMb != options.memoryMb || previous.debug != options.debug ||
        previous.log != options.log || previous.colorRed != options.colorRed ||
        previous.colorGreen != options.colorGreen || previous.colorBlue != options.colorBlue ||
        previous.colorSaturation != options.colorSaturation || previous.antiAliasing != options.antiAliasing ||
        previous.fxaaStrength != options.fxaaStrength || previous.fxaaPrecision != options.fxaaPrecision ||
        previous.smaaQuality != options.smaaQuality || previous.frameBlend != options.frameBlend ||
        previous.displayHz != options.displayHz)
        virtual_blur::configureSettings(options);
}
// Re-reads the profile file at most four times a second. Only the virtual
// target has a readable file; the module applies text its companion sent.
void refreshLiveConfig() {
#if RGT_HAS_LIVE_CONFIG_FILE
    if (liveConfigPath.empty()) return;
    const int64_t now = nowNs();
    int64_t next = nextLiveConfigCheckNs.load();
    if (now < next || !nextLiveConfigCheckNs.compare_exchange_strong(next, now + 250000000LL)) return;
    std::ifstream input(liveConfigPath);
    if (!input) return;
    applyConfig(input);
#endif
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
decltype(&glBlitFramebuffer) blitGl = nullptr, blitGl3 = nullptr;
decltype(&glGetIntegerv) getIntegerGl = nullptr, getIntegerGl1 = nullptr, getIntegerGl3 = nullptr;
decltype(&glGetFloatv) getFloatGl = nullptr, getFloatGl1 = nullptr, getFloatGl3 = nullptr;
decltype(&glDrawBuffers) drawBuffersGl = nullptr, drawBuffersGl3 = nullptr;
decltype(&glReadBuffer) readBufferGl = nullptr, readBufferGl3 = nullptr;
// glInvalidateFramebuffer and glDiscardFramebufferEXT.
using InvalidateFramebuffer = void (GL_APIENTRYP)(GLenum, GLsizei, const GLenum*);
InvalidateFramebuffer invalidateGl = nullptr, invalidateGl3 = nullptr, discardGl = nullptr;
decltype(&glGetFramebufferAttachmentParameteriv) attachmentGl = nullptr, attachmentGl3 = nullptr;
// The upscale redirect standing in for framebuffer 0 (the window) of this
// thread's current context; 0 when the window itself is framebuffer 0.
thread_local GLuint redirectFramebuffer = 0;
rgt::GlesRaster raster;
decltype(&eglGetCurrentDisplay) currentDisplay = nullptr;
decltype(&eglGetCurrentSurface) currentSurface = nullptr;
decltype(&eglSwapBuffers) swapEgl = nullptr;
PFNEGLSWAPBUFFERSWITHDAMAGEKHRPROC swapDamageKhr = nullptr;
PFNEGLSWAPBUFFERSWITHDAMAGEEXTPROC swapDamageExt = nullptr;
PFNEGLGETNEXTFRAMEIDANDROIDPROC getNextFrameIdAndroid = nullptr;
PFNEGLGETFRAMETIMESTAMPSANDROIDPROC getFrameTimestampsAndroid = nullptr;
PFNEGLGETFRAMETIMESTAMPSUPPORTEDANDROIDPROC getFrameTimestampSupportedAndroid = nullptr;
PFNEGLPRESENTATIONTIMEANDROIDPROC presentationTimeAndroid = nullptr;
PFN_vkCreateAndroidSurfaceKHR createVk = nullptr;
PFN_vkDestroySurfaceKHR destroyVk = nullptr;
PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR capsVk = nullptr;
PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR caps2Vk = nullptr;
PFN_vkCreateSwapchainKHR swapchainVk = nullptr;
PFN_vkQueuePresentKHR presentVk = nullptr;
PFN_vkAcquireNextImageKHR acquireVk = nullptr;
// Wall time of the game thread's last vkAcquireNextImageKHR: with frame
// generation it tells whether the game waits for the presenter.
thread_local int64_t lastAcquireNs = 0;

int64_t nowNs() {
    timespec time{};
    clock_gettime(CLOCK_MONOTONIC, &time);
    return int64_t(time.tv_sec) * 1000000000LL + time.tv_nsec;
}
struct Pacer {
    std::mutex mutex;
    int64_t next = 0;
    rgt::LowLatency latency;
    std::unique_ptr<rgt::GlesMarks> marks;  // of a GLES window
    int64_t loggedNs = 0;

    // VIRTUAL_LOW_LATENCY: before the game's frame goes out, and after.
    template <class Marks> void handing(Marks& marker, int64_t waitedNs) {
        std::lock_guard<std::mutex> lock(mutex);
        latency.handing(marker, nowNs(), waitedNs);
    }
    template <class Marks> void hold(Marks& marker) {
        std::lock_guard<std::mutex> lock(mutex);
        latency.frame(marker, nowNs);
        const int64_t now = nowNs();
        if (now - loggedNs < 5000000000LL) return;
        if (loggedNs > 0 && latency.frames > 0)
            __android_log_print(ANDROID_LOG_INFO, "VirtualLatency",
                                "Low latency: held %.1f ms a frame, GPU %.1f ms, game %.1f ms, margin %.1f ms, late %d of %d%s",
                                double(latency.heldNs) / 1e6 / latency.frames, double(latency.gpuNs) / 1e6,
                                double(latency.cpuNs) / 1e6, double(latency.marginNs) / 1e6, latency.late, latency.frames,
                                latency.paused ? ", paused" : "");
        loggedNs = now;
        latency.clear();
    }
    void release() {
        std::lock_guard<std::mutex> lock(mutex);
        latency = {};
        marks.reset();
        loggedNs = 0;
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
// Buffer size a game set on a window while frame generation is on, kept per
// window across the game's surfaces. Unity sets its scaled size and then
// recreates its EGL surface: the size went to the old redirect (or to the
// window, which the presenter resizes), so each new redirect starts from it.
// Guarded by |registry|.
struct GameSize { int width, height; };
std::map<ANativeWindow*, GameSize> gameSizes;
// The last size a game set on any window. Java can hand the game a new
// ANativeWindow for the same SurfaceView, so the window a size was set on
// is not always the one the next surface is created on.
GameSize lastGameSize{0, 0};
// Size diagnostics are limited: the platform drops a busy game's log lines.
std::atomic<int> sizeLogBudget{48};
bool sizeLog() { return sizeLogBudget.fetch_sub(1) > 0; }
bool rememberedGameSize(ANativeWindow* window, int& width, int& height);
void rememberGameSize(ANativeWindow* window, int width, int height);
// Android's own UI renderer (HWUI) runs on the thread "RenderThread".
bool onHwuiRenderThread() {
    char thread[16] = {};
    prctl(PR_GET_NAME, thread, 0, 0, 0);
    return std::strcmp(thread, "RenderThread") == 0;
}
// ---- Diagnostics: one-time lines under the "VirtualDiag" tag that say how a
// game draws (engine, API, sizes) and takes input, so a failure can be placed.
#define DIAG(...) __android_log_print(ANDROID_LOG_INFO, "VirtualDiag", __VA_ARGS__)
// Engine from the libraries it loaded. Scanned until one is recognized.
// Unity's own touch scaling changed between versions, so its version is part of the
// diagnosis. libunity.so carries it as a string ("4.6.9f1", "2017.4.40f1").
void logUnityVersion(std::string path) {
    std::thread([path] {
        FILE* file = std::fopen(path.c_str(), "rb");
        if (!file) return;
        std::vector<char> chunk(1 << 20);
        std::string carry;
        bool found = false;
        size_t read;
        while (!found && (read = std::fread(chunk.data(), 1, chunk.size(), file)) > 0) {
            std::string text = carry + std::string(chunk.data(), read);
            for (size_t i = 1; i + 6 < text.size() && !found; ++i) {
                if (text[i - 1] != '\0' || !std::isdigit(static_cast<unsigned char>(text[i]))) continue;
                size_t j = i;
                int parts = 0;
                long major = std::strtol(text.c_str() + i, nullptr, 10);
                while (parts < 3) {
                    size_t start = j;
                    while (j < text.size() && std::isdigit(static_cast<unsigned char>(text[j]))) ++j;
                    if (j == start) break;
                    ++parts;
                    if (parts < 3) { if (j < text.size() && text[j] == '.') ++j; else break; }
                }
                if (parts != 3 || j + 1 >= text.size() || !std::strchr("abfp", text[j])) continue;
                size_t k = j + 1;
                while (k < text.size() && std::isdigit(static_cast<unsigned char>(text[k]))) ++k;
                if (k == j + 1 || k >= text.size() || text[k] != '\0') continue;
                if (!((major >= 3 && major <= 6) || (major >= 2017 && major <= 2100))) continue;
                DIAG("Unity version %s", text.substr(i, k - i).c_str());
                found = true;
            }
            carry = text.size() > 32 ? text.substr(text.size() - 32) : text;
        }
        std::fclose(file);
        if (!found) DIAG("Unity version not found in %s", path.c_str());
    }).detach();
}
const char* engineName() {
    static std::atomic<const char*> found{nullptr};
    static std::atomic<int64_t> nextScanNs{0};
    if (const char* known = found.load()) return known;
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    const int64_t nowNs = int64_t(now.tv_sec) * 1000000000 + now.tv_nsec;
    if (nowNs < nextScanNs.load()) return "unrecognized (Java/custom)";
    nextScanNs = nowNs + 1000000000;
    struct Match { const char* library; const char* engine; };
    static const Match matches[] = {
        {"libunity.so", "Unity"}, {"libUE4.so", "Unreal 4"}, {"libUnreal.so", "Unreal 5"},
        {"libgodot_android.so", "Godot"}, {"libcocos2djs.so", "Cocos2d-x (JS)"},
        {"libcocos2dlua.so", "Cocos2d-x (Lua)"}, {"libcocos2dcpp.so", "Cocos2d-x"}, {"libcocos.so", "Cocos Creator"},
        {"libgdx.so", "libGDX"}, {"libyoyo.so", "GameMaker"}, {"libmonosgen-2.0.so", "Mono (MonoGame/Xamarin)"},
        {"libmonodroid.so", "Mono (MonoGame/Xamarin)"}, {"libminecraftpe.so", "Minecraft (Bedrock)"},
        {"libSDL2.so", "SDL2"}, {"libSDL3.so", "SDL3"}, {"libDefoldGame.so", "Defold"}, {"libsolar2d.so", "Solar2D"},
        {"libcorona.so", "Corona"}, {"libsfml-graphics.so", "SFML"}, {"libRenPy.so", "Ren'Py"},
    };
    struct Found { const char* engine = nullptr; std::string path; } result;
    dl_iterate_phdr([](dl_phdr_info* info, size_t, void* out) {
        if (!info->dlpi_name) return 0;
        const char* slash = std::strrchr(info->dlpi_name, '/');
        const char* name = slash ? slash + 1 : info->dlpi_name;
        for (const auto& match : matches) {
            if (std::strcmp(name, match.library) == 0) {
                auto* found = static_cast<Found*>(out);
                found->engine = match.engine;
                found->path = info->dlpi_name;
                return 1;
            }
        }
        return 0;
    }, &result);
    const char* engine = result.engine;
    if (engine) {
        const char* expected = nullptr;
        if (found.compare_exchange_strong(expected, engine) && std::strcmp(engine, "Unity") == 0)
            logUnityVersion(result.path);
    }
    return engine ? engine : "unrecognized (Java/custom)";
}
const char* surfaceOwner() { return onHwuiRenderThread() ? "HWUI (Android UI)" : "game"; }
std::mutex diagMutex;
std::set<EGLContext> diagContexts;
std::map<EGLContext, int> diagViewports;
std::atomic<int> diagViewportQueries{0};
// Sizes of a native window as the system reports them, not as the hooks below do.
decltype(&ANativeWindow_getWidth) windowWidthOriginal = nullptr;
decltype(&ANativeWindow_getHeight) windowHeightOriginal = nullptr;
int ownWidth(ANativeWindow* window) { return windowWidthOriginal ? windowWidthOriginal(window) : ANativeWindow_getWidth(window); }
int ownHeight(ANativeWindow* window) { return windowHeightOriginal ? windowHeightOriginal(window) : ANativeWindow_getHeight(window); }
// A surface whose own size is the reduced resolution (a SurfaceView fixed to it
// by Java VirtualScreen) is stretched over the screen: |width|, |height| become
// the size it is shown at. False for any other surface.
bool shownAtScreenSize(int& width, int& height) {
    int reducedWidth = requestedWidth.load(), reducedHeight = requestedHeight.load();
    int realWidth = realDisplayWidth.load(), realHeight = realDisplayHeight.load();
    if (reducedWidth <= 0 || realWidth <= 0 || width <= 0 || height <= 0) return false;
    if ((reducedWidth > reducedHeight) != (width > height)) std::swap(reducedWidth, reducedHeight);
    if ((realWidth > realHeight) != (width > height)) std::swap(realWidth, realHeight);
    if (realWidth <= reducedWidth || width > reducedWidth + 2 || height > reducedHeight + 2 ||
        width * 20 < reducedWidth * 17 || height * 20 < reducedHeight * 17) return false;
    int scaledWidth = int(std::lround(double(width) * realWidth / reducedWidth));
    int scaledHeight = int(std::lround(double(height) * realHeight / reducedHeight));
    if (std::abs(scaledWidth - realWidth) <= 3 && std::abs(scaledHeight - realHeight) <= 3) {
        scaledWidth = realWidth; scaledHeight = realHeight;
    }
    width = scaledWidth; height = scaledHeight;
    return true;
}
// Only a window that covers the screen (the game's) is rendered at the reduced
// size. A dialog, popup or toast over it keeps its own size: given the
// screen's reduced size, its drawing would be cropped and shifted.
bool coversScreen(int width, int height) {
    int realWidth = realDisplayWidth.load(), realHeight = realDisplayHeight.load();
    if (realWidth <= 0 || realHeight <= 0) return true;
    if ((realWidth > realHeight) != (width > height)) std::swap(realWidth, realHeight);
    return width * 100 >= realWidth * 85 && height * 100 >= realHeight * 85;
}
// Set when a game is given its resolution in its launch arguments (see
// setEnvironment): it renders at that size, but takes its touches in window
// pixels and maps them itself, as its touch controls are laid out (the GTA
// port's touches landed in the top-left third when scaled).
std::atomic<bool> touchesInWindowPixels{false};
// The resolution in a game's launch arguments ("-width=2376 -height=1080"),
// which RAGE (a GTA V port) renders at and sizes its swapchain by. Its
// launcher puts them into an environment variable; one chosen while the
// launcher saw the real display rendered at full size, and laid out the
// settings for the reduced display, drawn zoomed in. It becomes the reduced size.
bool reducedArgument(std::string& value, const char* name, int size) {
    const std::string key = std::string("-") + name;
    bool changed = false;
    for (size_t at = value.find(key); at != std::string::npos; at = value.find(key, at + key.size())) {
        if (at > 0 && value[at - 1] != ' ') continue;
        size_t digits = at + key.size();
        if (digits >= value.size() || (value[digits] != '=' && value[digits] != ' ')) continue;
        ++digits;
        size_t end = digits;
        while (end < value.size() && std::isdigit(static_cast<unsigned char>(value[end]))) ++end;
        if (end == digits) continue;
        value.replace(digits, end - digits, std::to_string(size));
        changed = true;
    }
    return changed;
}
// The value of "-width" or "-height" in |value|, 0 when it has none.
int argumentValue(const std::string& value, const char* name) {
    const std::string key = std::string("-") + name;
    for (size_t at = value.find(key); at != std::string::npos; at = value.find(key, at + key.size())) {
        if (at > 0 && value[at - 1] != ' ') continue;
        const size_t digits = at + key.size() + 1;
        if (digits > value.size() || (value[digits - 1] != '=' && value[digits - 1] != ' ')) continue;
        return std::atoi(value.c_str() + digits);
    }
    return 0;
}
decltype(&setenv) setenvOriginal = nullptr;
std::atomic<int> setenvLogBudget{24};
int setEnvironment(const char* name, const char* value, int overwrite) {
    // Names only: values can hold accounts and tokens.
    if (name && setenvLogBudget.fetch_sub(1) > 0) DIAG("Game environment sets %s", name);
    if (name && value && requestedWidth.load() > 0) {
        std::string arguments(value);
        const int argW = argumentValue(arguments, "width"), argH = argumentValue(arguments, "height");
        if (argW > 0 && argH > 0) {
            // Its launcher now offers the reduced display as native, and lower
            // sizes; whichever is chosen, touches stay in window pixels.
            if (!touchesInWindowPixels.exchange(true))
                DIAG("Game launch arguments in %s: -width=%d -height=%d; touches stay in window pixels", name, argW, argH);
            int width = requestedWidth.load(), height = requestedHeight.load();
            if ((argW > argH) != (width > height)) std::swap(width, height);
            // A size chosen while the launcher still saw the real display.
            if (argW > width && argH > height && coversScreen(argW, argH) &&
                reducedArgument(arguments, "width", width) && reducedArgument(arguments, "height", height)) {
                DIAG("Game launch arguments in %s: -width=%d -height=%d -> %dx%d", name, argW, argH, width, height);
                return setenvOriginal(name, arguments.c_str(), overwrite);
            }
        }
    }
    return setenvOriginal(name, value, overwrite);
}
// One touch space for every engine and API. Touches arrive in window pixels;
// a game that was told the reduced size (by the native window, EGL, Vulkan's
// surface extent or a SurfaceView fixed to it) draws in that size and takes
// touches as if they were in it, so each one landed too far right and down.
// What the game draws at is observed (its full-window GL viewport, its Vulkan
// swapchain extent): at the reduced size, touches are scaled to it; at the
// window's own size (the rendering is mapped for it), they are left alone.
// Java views apply the scale at dispatch (NativeCore.getVirtualTouchScale),
// NativeActivity games through their AInputQueue events below.
std::atomic<float> touchScaleX{1.f}, touchScaleY{1.f};
std::atomic<bool> touchSpaceKnown{false};
bool nearSize(int value, int expected) { return std::abs(value - expected) <= std::max(2, expected / 100); }
void observeGameSpace(int gameW, int gameH, int reducedW, int reducedH, int sourceW, int sourceH, const char* api) {
    if (gameW <= 0 || gameH <= 0 || sourceW <= 0 || sourceH <= 0 || reducedW <= 0 || reducedH <= 0) return;
    float scaleX = 1.f, scaleY = 1.f;
    if (touchesInWindowPixels.load()) {
        // Touches stay in window pixels.
    } else if ((reducedW < sourceW || reducedH < sourceH) && nearSize(gameW, reducedW) && nearSize(gameH, reducedH)) {
        scaleX = float(gameW) / float(sourceW);
        scaleY = float(gameH) / float(sourceH);
    } else if (!nearSize(gameW, sourceW) || !nearSize(gameH, sourceH)) {
        return;  // A letterboxed or partial viewport says nothing about the touch space.
    }
    float oldX = touchScaleX.exchange(scaleX), oldY = touchScaleY.exchange(scaleY);
    if (!touchSpaceKnown.exchange(true) || std::fabs(oldX - scaleX) > 1e-4f || std::fabs(oldY - scaleY) > 1e-4f)
        DIAG("Touch space: %s %dx%d in a %dx%d window (reduced %dx%d): touches scaled %.4f x %.4f",
             api, gameW, gameH, sourceW, sourceH, reducedW, reducedH, scaleX, scaleY);
}
// NativeActivity input: coordinates of the events the game takes from its
// AInputQueue are scaled when read. Other events (AMotionEvent_fromJava of a
// Java view's touch, already scaled at dispatch) are not.
std::mutex queueEventsMutex;
std::vector<const AInputEvent*> queueEvents;
bool fromQueue(const AInputEvent* event) {
    std::lock_guard<std::mutex> lock(queueEventsMutex);
    return std::find(queueEvents.begin(), queueEvents.end(), event) != queueEvents.end();
}
bool scalesQueueEvent(const AInputEvent* event) {
    return (touchScaleX.load() != 1.f || touchScaleY.load() != 1.f) && event && fromQueue(event);
}
decltype(&AMotionEvent_getX) motionX = nullptr;
decltype(&AMotionEvent_getY) motionY = nullptr;
decltype(&AMotionEvent_getRawX) motionRawX = nullptr;
decltype(&AMotionEvent_getRawY) motionRawY = nullptr;
decltype(&AMotionEvent_getHistoricalX) motionHistoricalX = nullptr;
decltype(&AMotionEvent_getHistoricalY) motionHistoricalY = nullptr;
decltype(&AMotionEvent_getHistoricalRawX) motionHistoricalRawX = nullptr;
decltype(&AMotionEvent_getHistoricalRawY) motionHistoricalRawY = nullptr;
float scaledX(const AInputEvent* event, float value) { return scalesQueueEvent(event) ? value * touchScaleX.load() : value; }
float scaledY(const AInputEvent* event, float value) { return scalesQueueEvent(event) ? value * touchScaleY.load() : value; }
float gotMotionX(const AInputEvent* e, size_t i) { return scaledX(e, motionX(e, i)); }
float gotMotionY(const AInputEvent* e, size_t i) { return scaledY(e, motionY(e, i)); }
float gotMotionRawX(const AInputEvent* e, size_t i) { return scaledX(e, motionRawX(e, i)); }
float gotMotionRawY(const AInputEvent* e, size_t i) { return scaledY(e, motionRawY(e, i)); }
float gotHistoricalX(const AInputEvent* e, size_t i, size_t h) { return scaledX(e, motionHistoricalX(e, i, h)); }
float gotHistoricalY(const AInputEvent* e, size_t i, size_t h) { return scaledY(e, motionHistoricalY(e, i, h)); }
float gotHistoricalRawX(const AInputEvent* e, size_t i, size_t h) { return scaledX(e, motionHistoricalRawX(e, i, h)); }
float gotHistoricalRawY(const AInputEvent* e, size_t i, size_t h) { return scaledY(e, motionHistoricalRawY(e, i, h)); }
decltype(&AInputQueue_finishEvent) inputQueueFinishEvent = nullptr;
void finishedInputEvent(AInputQueue* queue, AInputEvent* event, int handled) {
    {
        std::lock_guard<std::mutex> lock(queueEventsMutex);
        queueEvents.erase(std::remove(queueEvents.begin(), queueEvents.end(), event), queueEvents.end());
    }
    inputQueueFinishEvent(queue, event, handled);
}
// Native touch input: NativeActivity games read touches from an AInputQueue.
decltype(&AInputQueue_getEvent) inputQueueGetEvent = nullptr;
std::atomic<bool> loggedNativeInput{false};
int32_t gotInputEvent(AInputQueue* queue, AInputEvent** event) {
    int32_t result = inputQueueGetEvent(queue, event);
    if (result >= 0 && event && *event && AInputEvent_getType(*event) == AINPUT_EVENT_TYPE_MOTION) {
        std::lock_guard<std::mutex> lock(queueEventsMutex);
        // Events are finished in order; a game that never finishes one must not grow this.
        if (queueEvents.size() >= 64) queueEvents.erase(queueEvents.begin());
        queueEvents.push_back(*event);
    }
    if (result >= 0 && event && *event && AInputEvent_getType(*event) == AINPUT_EVENT_TYPE_MOTION &&
        (AMotionEvent_getAction(*event) & AMOTION_EVENT_ACTION_MASK) == AMOTION_EVENT_ACTION_DOWN &&
        !loggedNativeInput.exchange(true)) {
        DIAG("Input path: native AInputQueue (NativeActivity) first touch=%.0f,%.0f raw=%.0f,%.0f engine=%s",
             AMotionEvent_getX(*event, 0), AMotionEvent_getY(*event, 0),
             AMotionEvent_getRawX(*event, 0), AMotionEvent_getRawY(*event, 0), engineName());
    }
    return result;
}
// Guards the window maps below and the measured sizes of their windows.
std::mutex registry;
struct Window {
    ANativeWindow* native;
    int width, height, sourceWidth, sourceHeight;
    EGLConfig eglConfig = EGL_NO_CONFIG_KHR;
    std::mutex renderMutex;
    // Frame generation redirect: the game renders into the session's
    // window and the session presents to |native|.
    std::shared_ptr<fgv2::Session> frameGen;
    // Buffer size the game renders at on a redirected window (0 = the
    // window's own): the redirect's buffers and its EGL surface have it.
    // ANativeWindow_getWidth/getHeight keep answering with the window's own
    // size, as on Android, where they report the consumer's default size
    // whatever buffer size was set: Unity maps touches with it.
    std::atomic<int> gameWidth{0}, gameHeight{0};
    // Pixel format of the redirect's buffers for a GLES game (0 = the
    // driver's). A size set with format 0 resets a window to its default
    // format, and the redirect's default is the reader's private one, which
    // the driver may allocate as YUV: a GLES config without a native visual
    // (wgpu's, Minecraft through Starling) then rendered into it and the
    // screen showed solid green.
    int32_t redirectFormat = 0;
    int32_t targetGeometry(int32_t width, int32_t height, int32_t format) const {
        return geometry ? geometry(target(), width, height, frameGen && format == 0 ? redirectFormat : format) : -1;
    }
    Pacer pacer;
    std::deque<EGLuint64KHR> pendingDisplayFrames;
    bool displayTimestampSupportChecked = false;
    bool displayTimestampSupported = false;
    bool displayTimestampsEnabled = false;
    bool displayMetricSourceActive = false;
    int64_t lastDisplayNs=0, displayReportNs=0, displayGapSum=0, displayGapMin=0, displayGapMax=0;
    unsigned displayGapCount=0, displayedFrames=0, displayInvalid=0;
    std::mutex frameRateMutex;
    float hintedFrameRate = 0.f;
    int64_t lastFrameRateHintNs = 0;
    // With an upscaler the window keeps its full-size buffer: the game
    // rasterizes into a reduced region of it and the swap hook upscales that
    // region. With frame generation its presenter upscales what it shows and
    // this stays off. Otherwise the buffer itself is reduced and the compositor scales.
    // Either way the game is told the reduced size and sizes its rendering by
    // it: GLES through eglQuerySurface (see fullBuffers), Vulkan through the
    // surface's extent while its swapchain images have the full size.
    std::atomic<bool> upscale{false};
    const bool vulkan;
    // A game window rendered at a reduced size: the upscaler can be switched
    // on and off for it while the game runs.
    bool upscaleEligible = false;
    // Set when the context or the pass cannot upscale; stays off for this window.
    std::atomic<bool> upscaleBlocked{false};
    // Mode of the pass. Kept while switching off so the last full-size frame
    // is still upscaled.
    std::atomic<int> upscaleMode{virtual_blur::UpscaleOff};
    // A game's window, not the Android UI's (HWUI): its drawing size is its touch space.
    const bool gameWindow;
    // The window's own size when it was last measured.
    int measuredWidth = 0, measuredHeight = 0;
    // No redirect could be made for this window: its back buffer is copied.
    bool redirectFailed = false;
    Window(ANativeWindow* value, bool upscaleCandidate, bool vulkanWindow = false)
        : native(value), vulkan(vulkanWindow), gameWindow(upscaleCandidate) {
        ANativeWindow_acquire(native);
        gameWindows += gameWindow;
        measure(ownWidth(native), ownHeight(native));
        upscaleMode = upscalerMode.load();
        upscale = upscaleEligible && upscaleMode.load() != virtual_blur::UpscaleOff;
    }
    void measure(int ownW, int ownH) {
        measuredWidth = ownW; measuredHeight = ownH;
        sourceWidth = ownW; sourceHeight = ownH;
        width = requestedWidth.load(); height = requestedHeight.load();
        if ((sourceWidth > sourceHeight) != (width > height)) std::swap(width, height);
        // A surface sized to the reduced resolution is shown at screen size.
        shownAtScreenSize(sourceWidth, sourceHeight);
        if (sourceWidth > 0 && sourceHeight > 0 && !coversScreen(sourceWidth, sourceHeight)) width = height = 0;
        if (!gameWindow && !androidUiReduced.load()) width = height = 0;
        upscaleEligible = gameWindow &&
            width > 0 && height > 0 && sourceWidth > 0 && sourceHeight > 0 &&
            width <= sourceWidth && height <= sourceHeight && (width < sourceWidth || height < sourceHeight);
    }
    // Windows of this process a game draws into itself.
    static inline std::atomic<int> gameWindows{0};
    // A dialog, menu or toast of the Android UI over the game, or a view layer as
    // large as the screen while the game draws into a surface of its own. Its frames
    // are not the game's: not counted, not capped, and shown without effects.
    bool overGame() const {
        return !gameWindow && sourceWidth > 0 && sourceHeight > 0 &&
            (gameWindows.load() > 0 || !coversScreen(sourceWidth, sourceHeight));
    }
    // A GLES window resized or rotated since it was measured (a game that
    // creates its surface before turning to landscape, a dialog that grows):
    // the reduced size and the upscaler follow from the next frame on, and so
    // do the buffers of a redirect, which nothing else resizes.
    void followWindowSize() {
        if (vulkan) return;
        const int ownW = ownWidth(native), ownH = ownHeight(native);
        if (ownW <= 0 || ownH <= 0 || (ownW == measuredWidth && ownH == measuredHeight)) return;
        const int oldWidth = sourceWidth, oldHeight = sourceHeight;
        {
            std::lock_guard<std::mutex> lock(registry);
            measure(ownW, ownH);
        }
        if (frameGen) {
            // Unless the game chose a size itself: it sets the next one too.
            if (width > 0 && height > 0) targetGeometry(width, height, 0);
            else if (gameWidth.load() <= 0) targetGeometry(ownW, ownH, 0);
            fgv2::setOutputScale(frameGen, outputScale());
            __android_log_print(ANDROID_LOG_INFO, "VirtualFrameGen", "Window %p resized %dx%d -> %dx%d, redirect render=%dx%d",
                                native, oldWidth, oldHeight, sourceWidth, sourceHeight, width, height);
            return;
        }
        const int mode = upscalerMode.load();
        if (upscaleEligible && mode != virtual_blur::UpscaleOff && !upscaleBlocked.load()) upscaleMode = mode;
        upscale = upscaleEligible && !upscaleBlocked.load() && mode != virtual_blur::UpscaleOff;
        if (width <= 0 || height <= 0) {
            // No longer reduced: the window's own buffers again.
            if (geometry) geometry(native, 0, 0, 0);
        }
        apply();
        __android_log_print(ANDROID_LOG_INFO, "VirtualRender", "Window %p resized %dx%d -> %dx%d render=%dx%d upscaler=%d",
                            native, oldWidth, oldHeight, sourceWidth, sourceHeight, width, height, upscale.load() ? 1 : 0);
    }
    // What the frame generation presenter upscales the shown frames to.
    fgv2::OutputScale outputScale() const {
        const int mode = upscalerMode.load();
        if (!upscaleEligible || mode == virtual_blur::UpscaleOff) return {};
        return {mode, sourceWidth, sourceHeight};
    }
    // Vulkan: the full-size images for a swapchain requested at the reduced
    // size, or {0, 0} when it is not one.
    VkExtent2D fullVkExtent(VkExtent2D requested) const {
        if (!upscale.load() || upscaleBlocked.load() || width <= 0 || height <= 0) return {0, 0};
        if (requested.width == uint32_t(width) && requested.height == uint32_t(height))
            return {uint32_t(sourceWidth), uint32_t(sourceHeight)};
        if (requested.width == uint32_t(height) && requested.height == uint32_t(width))
            return {uint32_t(sourceHeight), uint32_t(sourceWidth)};
        return {0, 0};
    }
    // Follow the live setting after this frame's pass: switching on gives the
    // next buffer the full size, switching off returns to the reduced one.
    void syncUpscale() {
        if (frameGen) {
            fgv2::setOutputScale(frameGen, outputScale());
            return;
        }
        const int mode = upscalerMode.load();
        const bool wanted = upscaleEligible && !upscaleBlocked.load() && mode != virtual_blur::UpscaleOff;
        if (wanted) upscaleMode = mode;
        if (upscale.exchange(wanted) == wanted) return;
        __android_log_print(ANDROID_LOG_INFO, "VirtualUpscale", "Upscaler %s for %dx%d window (mode %d)",
                            wanted ? "on" : "off", width, height, mode);
        apply();
    }
    // Fall back to the reduced buffer from the next dequeued buffer on.
    void stopUpscale(const char* reason) {
        upscaleBlocked = true;
        if (!upscale.exchange(false)) return;
        __android_log_print(ANDROID_LOG_WARN, "VirtualUpscale", "Upscaler off for %dx%d window (%s); using system scaling",
                            width, height, reason);
        apply();
    }
    ~Window() {
        if (displayMetricSourceActive) setDisplayedSourceActive(false);
        fgv2::destroySession(frameGen);
        gameWindows -= gameWindow;
        ANativeWindow_release(native);
    }
    // Starts the redirect at the size the game will render at. Android's own
    // UI renderer (HWUI, thread "RenderThread") draws the activity window
    // above the game's SurfaceView: redirecting it would repaint that window
    // opaque and hide the game, so only the game's surfaces are redirected.
    void startFrameGen() {
        char thread[16] = {};
        prctl(PR_GET_NAME, thread, 0, 0, 0);
        if (std::strcmp(thread, "RenderThread") == 0) return;
        int bufferWidth = width, bufferHeight = height;
        if (bufferWidth <= 0 || bufferHeight <= 0) {
            int setWidth = 0, setHeight = 0;
            if (rememberedGameSize(native, setWidth, setHeight)) {
                bufferWidth = setWidth;
                bufferHeight = setHeight;
                gameWidth = setWidth;
                gameHeight = setHeight;
            } else {
                bufferWidth = ownWidth(native);
                bufferHeight = ownHeight(native);
            }
        }
        frameGen = fgv2::createSession(native, bufferWidth, bufferHeight, outputScale());
        if (frameGen) {
            upscale = false;
            __android_log_print(ANDROID_LOG_INFO, "VirtualFrameGen",
                "Frame generation redirect %dx%d x%d", bufferWidth, bufferHeight, fgv2::multiplier());
        }
    }
    ANativeWindow* target() const {
        ANativeWindow* redirected = fgv2::sessionWindow(frameGen);
        return redirected ? redirected : native;
    }
    // An upscaled GLES window on its own (not redirected): full-size buffers,
    // and the full size as the window's own too. The GLES driver sizes the
    // surface by the window's size (the one setBuffersGeometry sets), not by
    // its buffers: told the reduced size it rendered only into a corner of
    // the full buffer and reported the reduced size to the upscale pass, which
    // then had nothing to upscale. The game is still told the reduced size,
    // by eglQuerySurface, and its viewport is mapped into it.
    // Only the window size is set (setBuffersGeometry), never the buffer
    // dimensions (ANativeWindow_setBuffersDimensions): the driver sets those
    // itself, swapped, for a window it renders pre-rotated (a landscape game
    // on a portrait phone). Setting them unswapped made the compositor read
    // the buffer with the wrong layout (repeated, sheared bands).
    bool fullBuffers() const { return !vulkan && !frameGen && upscale.load(); }
    int bufferWidth() const { return fullBuffers() ? sourceWidth : width; }
    int bufferHeight() const { return fullBuffers() ? sourceHeight : height; }
    void apply() {
        if (width > 0 && height > 0 && geometry) {
            if (fullBuffers()) geometry(native, sourceWidth, sourceHeight, 0);
            else targetGeometry(width, height, 0);
        }
        // A redirect that could not start leaves the game on its window, at
        // the size it set for the redirect.
        else if (!frameGen && gameWidth.load() > 0 && gameHeight.load() > 0 && geometry)
            geometry(native, gameWidth.load(), gameHeight.load(), 0);
        applyFrameRate();
    }
    // The presenter hints redirected windows itself.
    void applyFrameRate() {
        if (!setWindowFrameRate || frameGen) return;
        const int64_t targetInterval = interval.load();
        float target = targetInterval > 0 ? float(1e9 / targetInterval) : 0.f;
        const float displayMax = displayCeilingHz();
        if (target <= 0.f && configuredDisplayRate.load() > 0.f) target = displayMax;
        if (displayMax > 0.f) target = std::min(target, displayMax);
        const int64_t now = nowNs();
        std::lock_guard<std::mutex> lock(frameRateMutex);
        if (target == hintedFrameRate && (target == 0.f || now - lastFrameRateHintNs < 1000000000LL)) return;
        const int result = setWindowFrameRate(native, target, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT);
        lastFrameRateHintNs = now;
        if (result == 0) {
            if (target != hintedFrameRate)
                __android_log_print(ANDROID_LOG_INFO, "VirtualRender", "Display rate hint %.1f Hz", target);
            hintedFrameRate = target;
        }
    }
};
using EglKey = std::pair<EGLDisplay, EGLSurface>;
std::map<EglKey, std::shared_ptr<Window>> eglWindows;
std::map<EglKey, std::shared_ptr<Pacer>> eglPacers;
std::map<EglKey, EGLint> requestedSwapIntervals;
std::set<EglKey> uncappedEglSurfaces;
std::map<VkSurfaceKHR, std::shared_ptr<Window>> vkWindows;
std::map<VkQueue, std::shared_ptr<Pacer>> vkPacers;
std::map<VkSwapchainKHR, std::weak_ptr<Window>> vkSwapchains;
// Swapchains of windows rendered at a reduced size, and whether their images
// have the full size with the upscale pass.
struct VkUpscaleTarget {
    std::weak_ptr<Window> window;
    bool upscaled = false;
};
std::map<VkSwapchainKHR, VkUpscaleTarget> vkUpscaleTargets;
bool rememberedGameSize(ANativeWindow* window, int& width, int& height) {
    std::lock_guard<std::mutex> lock(registry);
    auto found = gameSizes.find(window);
    const GameSize size = found != gameSizes.end() ? found->second : lastGameSize;
    if (size.width <= 0 || size.height <= 0) return false;
    width = size.width;
    height = size.height;
    return true;
}
// Caller holds |registry|. A size of 0 returns the window to its own size.
void rememberGameSize(ANativeWindow* window, int width, int height) {
    if (width <= 0 || height <= 0) {
        gameSizes.erase(window);
        lastGameSize = {0, 0};
        return;
    }
    lastGameSize = {width, height};
    // Windows are not reference-held here; keep the few a game uses.
    if (gameSizes.size() >= 8 && gameSizes.find(window) == gameSizes.end()) gameSizes.clear();
    gameSizes[window] = {width, height};
}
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
        setDisplayedSourceActive(false);
    }
    window->pendingDisplayFrames.clear();
    window->lastDisplayNs=window->displayReportNs=window->displayGapSum=window->displayGapMin=window->displayGapMax=0;
    window->displayGapCount=window->displayedFrames=window->displayInvalid=0;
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
            __android_log_print(ANDROID_LOG_INFO, "VirtualDisplayMetrics",
                "EGL display FPS unavailable: EGL_ANDROID_get_frame_timestamps or display-present timestamp unsupported");
        }
    }
    if (!window->displayTimestampSupported) return false;
    if (!window->displayTimestampsEnabled) {
        if (surfaceAttribEgl(display, surface, EGL_TIMESTAMPS_ANDROID, EGL_TRUE) != EGL_TRUE) {
            window->displayTimestampSupported = false;
            __android_log_print(ANDROID_LOG_WARN, "VirtualDisplayMetrics",
                "EGL display FPS unavailable: enabling frame timestamps failed (eglError=0x%x)", eglGetError());
            return false;
        }
        window->displayTimestampsEnabled = true;
    }
    if (!window->displayMetricSourceActive) {
        window->displayMetricSourceActive = true;
        setDisplayedSourceActive(true);
        __android_log_print(ANDROID_LOG_INFO, "VirtualDisplayMetrics", "EGL display-present timestamps active");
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

    window->pendingDisplayFrames.push_back(frameId);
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
            display, surface, *it, 1, &presentTimestamp, &presentTime);
        ++queried;
        if (queriedTimestamp != EGL_TRUE || presentTime != EGL_TIMESTAMP_PENDING_ANDROID) {
            if (queriedTimestamp == EGL_TRUE && recordUniqueDisplayTimestamp(presentTime)) {
                displayedPresents.fetch_add(1, std::memory_order_relaxed);
                ++window->displayedFrames;
                if(window->lastDisplayNs>0&&presentTime>window->lastDisplayNs){
                    const int64_t gap=presentTime-window->lastDisplayNs;
                    if(gap<1000000000LL){
                        window->displayGapSum+=gap;
                        window->displayGapMin=window->displayGapCount?std::min(window->displayGapMin,gap):gap;
                        window->displayGapMax=std::max(window->displayGapMax,gap);
                        ++window->displayGapCount;
                    }
                }
                window->lastDisplayNs=std::max(window->lastDisplayNs,int64_t(presentTime));
            } else if(queriedTimestamp==EGL_TRUE && presentTime==EGL_TIMESTAMP_INVALID_ANDROID) {
                ++window->displayInvalid;
            }
            it = window->pendingDisplayFrames.erase(it);
        } else {
            ++it;
        }
    }
    const int64_t reportNow=nowNs();
    if(!window->displayReportNs)window->displayReportNs=reportNow;
    if(reportNow-window->displayReportNs>=1000000000LL){
        const double seconds=double(reportNow-window->displayReportNs)/1e9;
        __android_log_print(ANDROID_LOG_INFO,"VirtualDisplayCadence",
            "api=GLES displayedFPS=%.1f gapAvgMs=%.2f gapMinMs=%.2f gapMaxMs=%.2f gapSamples=%u invalidTimestamp=%u",
            window->displayedFrames/seconds,
            window->displayGapCount?window->displayGapSum/(1e6*window->displayGapCount):-1.0,
            window->displayGapCount?window->displayGapMin/1e6:-1.0,
            window->displayGapCount?window->displayGapMax/1e6:-1.0,
            window->displayGapCount,window->displayInvalid);
        window->displayReportNs=reportNow;
        window->displayGapSum=window->displayGapMin=window->displayGapMax=0;
        window->displayGapCount=window->displayedFrames=window->displayInvalid=0;
    }
    publishFpsIfDue();
    return result;
}
void applyEglSwapInterval(EGLDisplay display, EGLSurface surface, bool force = false) {
    if (!swapIntervalEgl || surface == EGL_NO_SURFACE) return;
    const auto window = findEgl(display, surface);
    // Android's own UI follows the display; uncapped, a menu over the game stutters.
    if (!window || !window->gameWindow) return;
    EglKey key{display, surface};
    bool uncapped = bypassVsync.load();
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
    if (fgv2::onPresenterThread()) return swapIntervalEgl(display, requested);
    EGLSurface surface = eglGetCurrentSurface(EGL_DRAW);
    const auto window = surface != EGL_NO_SURFACE ? findEgl(display, surface) : nullptr;
    const bool tracked = window && window->gameWindow;
    EglKey key{display, surface};
    if (tracked) { std::lock_guard<std::mutex> lock(registry); requestedSwapIntervals[key] = requested; }
    bool uncapped = tracked && bypassVsync.load();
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
// The real value, not the one reported to the game.
void rawInteger(GLenum name, GLint* data) {
    if (getIntegerGl) getIntegerGl(name, data);
    else if (getIntegerGl3) getIntegerGl3(name, data);
    else if (getIntegerGl1) getIntegerGl1(name, data);
    else glGetIntegerv(name, data);
}
// After eglMakeCurrent and each swap: while the current draw surface is an
// upscaled GLES window, the game's framebuffer 0 is the surface's redirect:
// it renders the reduced frame there, and the swap upscales it onto the
// window. The window's back buffer is never read, so a driver may store it
// pre-rotated (a landscape game on a portrait phone). Otherwise framebuffer
// 0 is the window again. Framebuffers of the game's own stay bound.
void syncRedirect(EGLDisplay display, EGLSurface draw, const std::shared_ptr<Window>& window) {
    if (!bindGl) return;
    const bool wanted = window && !window->vulkan && !window->frameGen && !window->redirectFailed &&
        window->upscale.load() && !window->upscaleBlocked.load() && window->width > 0 && window->height > 0;
    if (!wanted && !redirectFramebuffer && !virtual_blur::hasUpscaleRedirectsGles()) return;
    const bool previous = internalRendering;
    internalRendering = true;
    GLuint next = 0;
    if (wanted) {
        next = virtual_blur::upscaleRedirectGles(display, draw, window->width, window->height, window->upscaleMode.load());
        if (!next) window->redirectFailed = true;
    } else if (window) {
        virtual_blur::releaseUpscaleRedirectGles(draw);
    }
    GLint drawBinding = 0, readBinding = 0;
    rawInteger(GL_DRAW_FRAMEBUFFER_BINDING, &drawBinding);
    rawInteger(GL_READ_FRAMEBUFFER_BINDING, &readBinding);
    // Bound to the window, or to a redirect that no longer stands for it.
    auto stale = [next](GLint binding) {
        return GLuint(binding) != next && (binding == 0 || virtual_blur::isUpscaleRedirectGles(GLuint(binding)));
    };
    if (stale(drawBinding)) bindGl(GL_DRAW_FRAMEBUFFER, next);
    if (stale(readBinding)) bindGl(GL_READ_FRAMEBUFFER, next);
    redirectFramebuffer = next;
    internalRendering = previous;
}
// A redirect deleted with its surface or context no longer stands for framebuffer 0.
void forgetDeletedRedirect() {
    if (!redirectFramebuffer) return;
    const bool previous = internalRendering;
    internalRendering = true;
    if (!virtual_blur::isUpscaleRedirectGles(redirectFramebuffer)) redirectFramebuffer = 0;
    internalRendering = previous;
}
EGLBoolean madeCurrentEgl(EGLDisplay display, EGLSurface draw, EGLSurface read, EGLContext context) {
    EGLBoolean result = makeCurrentEgl(display, draw, read, context);
    if (result == EGL_TRUE && context != EGL_NO_CONTEXT && !fgv2::onPresenterThread() && !internalRendering) {
        bool first;
        { std::lock_guard<std::mutex> lock(diagMutex); first = diagContexts.insert(context).second; }
        if (first) {
            EGLint client = 0, width = 0, height = 0;
            eglQueryContext(display, context, EGL_CONTEXT_CLIENT_VERSION, &client);
            if (draw != EGL_NO_SURFACE && queryEgl) {
                queryEgl(display, draw, EGL_WIDTH, &width);
                queryEgl(display, draw, EGL_HEIGHT, &height);
            }
            const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
            const char* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
            DIAG("Render API: OpenGL ES %d context=%p owner=%s engine=%s version=\"%s\" gpu=\"%s\" surface=%dx%d window=%s",
                 client, context, surfaceOwner(), engineName(), version ? version : "?", renderer ? renderer : "?",
                 width, height, draw == EGL_NO_SURFACE ? "none" : findEgl(display, draw) ? "tracked" : "offscreen/untracked");
        }
    }
    // Only windows with a reduced resolution can upscale.
    if (result == EGL_TRUE && context != EGL_NO_CONTEXT && draw != EGL_NO_SURFACE &&
        requestedWidth.load() > 0 && !fgv2::onPresenterThread()) {
        auto window = findEgl(display, draw);
        if (window && !window->frameGen && window->upscaleEligible && !window->upscaleBlocked.load() &&
            !virtual_blur::currentContextSupportsGles3(display))
            window->stopUpscale("context is not GLES 3");
    }
    if (result == EGL_TRUE && !fgv2::onPresenterThread() && !internalRendering) {
        if (context == EGL_NO_CONTEXT) redirectFramebuffer = 0;
        else if (requestedWidth.load() > 0)
            syncRedirect(display, draw, draw == EGL_NO_SURFACE ? nullptr : findEgl(display, draw));
    }
    if (result == EGL_TRUE && context != EGL_NO_CONTEXT && bypassVsync.load() && !fgv2::onPresenterThread()) {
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
bool passThrough() { return internalRendering || fgv2::onPresenterThread(); }
std::map<EGLContext, int> observedViewports;
// The first full-window viewports of each game context tell its touch space.
void observeViewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    if (x != 0 || y != 0 || !raster.currentContext || !currentDisplay || !currentSurface || onHwuiRenderThread()) return;
    EGLContext context = raster.currentContext();
    {
        std::lock_guard<std::mutex> lock(diagMutex);
        if (observedViewports[context] >= 30) return;
    }
    auto window = findEgl(currentDisplay(), currentSurface(EGL_DRAW));
    if (!window || !window->gameWindow || window->width <= 0) return;
    GLint framebuffer = 0;
    if (raster.getInteger) raster.getInteger(GL_FRAMEBUFFER_BINDING, &framebuffer);
    if (framebuffer != 0) return;
    { std::lock_guard<std::mutex> lock(diagMutex); ++observedViewports[context]; }
    observeGameSpace(w, h, window->width, window->height, window->sourceWidth, window->sourceHeight, "GL viewport");
}
void viewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    if (!viewportGl) return;
    if (passThrough()) { viewportGl(x, y, w, h); return; }
    observeViewport(x, y, w, h);
    raster.viewport(x, y, w, h);
    // The first few window viewports of each context: whether the game draws in
    // window (source) or reduced coordinates, and what was applied.
    if (!raster.currentContext) return;
    EGLContext context = raster.currentContext();
    {
        std::lock_guard<std::mutex> lock(diagMutex);
        if (diagViewports[context] >= 3) return;
    }
    GLint framebuffer = 0;
    if (raster.getInteger) raster.getInteger(GL_FRAMEBUFFER_BINDING, &framebuffer);
    rgt::RasterSize size{};
    if (framebuffer != 0 || !rasterSize(size)) return;
    GLint applied[4] = {};
    if (raster.getInteger) raster.getInteger(GL_VIEWPORT, applied);
    { std::lock_guard<std::mutex> lock(diagMutex); ++diagViewports[context]; }
    DIAG("GL viewport game=%d,%d %dx%d applied=%d,%d %dx%d window=%dx%d buffer=%dx%d (%s)",
         x, y, w, h, applied[0], applied[1], applied[2], applied[3], size.sourceWidth, size.sourceHeight,
         size.width, size.height,
         applied[2] != w || applied[3] != h ? "scaled to buffer" : "unchanged");
}
void scissor(GLint x, GLint y, GLsizei w, GLsizei h) { if (scissorGl) { if(passThrough())scissorGl(x,y,w,h);else raster.scissor(x, y, w, h); } }
void bindFramebuffer(GLenum target, GLuint name) {
    if (!bindGl) return;
    rgt::render_tap::gles::notifyBindFramebuffer(target, name);
    if (passThrough()) { bindGl(target, name); return; }
    if (name == 0) name = redirectFramebuffer;
    raster.bind(target, name);
}
// Whether the redirect is bound to |target| (standing in for the window there).
bool redirectBound(GLenum target) {
    if (!redirectFramebuffer || passThrough()) return false;
    GLint binding = 0;
    rawInteger(target == GL_READ_FRAMEBUFFER ? GL_READ_FRAMEBUFFER_BINDING : GL_DRAW_FRAMEBUFFER_BINDING, &binding);
    return GLuint(binding) == redirectFramebuffer;
}
// The redirect's attachment for a window buffer (GL_BACK, GL_COLOR, GL_DEPTH, GL_STENCIL).
GLenum redirectAttachment(GLenum buffer) {
    switch (buffer) {
        case GL_BACK: case GL_COLOR: return GL_COLOR_ATTACHMENT0;
        case GL_DEPTH: return GL_DEPTH_ATTACHMENT;
        case GL_STENCIL: return GL_STENCIL_ATTACHMENT;
        default: return buffer;
    }
}
// The game sees the window wherever the redirect stands for it.
void reportWindow(GLenum name, GLint* data) {
    if (!data || !redirectFramebuffer || passThrough()) return;
    switch (name) {
        case GL_DRAW_FRAMEBUFFER_BINDING: case GL_READ_FRAMEBUFFER_BINDING:
            if (GLuint(*data) == redirectFramebuffer) *data = 0;
            break;
        case GL_DRAW_BUFFER0:
            if (*data == GL_COLOR_ATTACHMENT0 && redirectBound(GL_DRAW_FRAMEBUFFER)) *data = GL_BACK;
            break;
        case GL_READ_BUFFER:
            if (*data == GL_COLOR_ATTACHMENT0 && redirectBound(GL_READ_FRAMEBUFFER)) *data = GL_BACK;
            break;
        default: break;
    }
}
template<decltype(&glDrawBuffers)* Original>
void drawBuffers(GLsizei count, const GLenum* buffers) {
    const auto original = *Original;
    if (!original) return;
    if (count == 1 && buffers && buffers[0] == GL_BACK && redirectBound(GL_DRAW_FRAMEBUFFER)) {
        const GLenum attachment = GL_COLOR_ATTACHMENT0;
        original(1, &attachment);
        return;
    }
    original(count, buffers);
}
template<decltype(&glReadBuffer)* Original>
void readBuffer(GLenum buffer) {
    const auto original = *Original;
    if (!original) return;
    original(buffer == GL_BACK && redirectBound(GL_READ_FRAMEBUFFER) ? GL_COLOR_ATTACHMENT0 : buffer);
}
// Window attachments are named GL_COLOR, GL_DEPTH and GL_STENCIL.
template<InvalidateFramebuffer* Original>
void invalidateFramebuffer(GLenum target, GLsizei count, const GLenum* attachments) {
    const auto original = *Original;
    if (!original) return;
    GLenum mapped[8];
    if (count <= 0 || count > 8 || !attachments || !redirectBound(target)) { original(target, count, attachments); return; }
    for (GLsizei i = 0; i < count; ++i) mapped[i] = redirectAttachment(attachments[i]);
    original(target, count, mapped);
}
template<decltype(&glGetFramebufferAttachmentParameteriv)* Original>
void attachmentParameter(GLenum target, GLenum attachment, GLenum name, GLint* data) {
    const auto original = *Original;
    if (!original) return;
    if ((attachment != GL_BACK && attachment != GL_DEPTH && attachment != GL_STENCIL) || !redirectBound(target)) {
        original(target, attachment, name, data);
        return;
    }
    original(target, redirectAttachment(attachment), name, data);
    if (data && name == GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE && *data != GL_NONE) *data = GL_FRAMEBUFFER_DEFAULT;
}
// One replacement per library: each must forward to its own original.
template<decltype(&glGetIntegerv)* Original>
void getInteger(GLenum name, GLint* data) {
    GLint rect[4];
    if (data && !passThrough() && raster.query(name, rect)) {
        std::copy(rect, rect + 4, data);
        if (diagViewportQueries.fetch_add(1) == 0)
            DIAG("Game queried %s; reported game coordinates %d,%d %dx%d",
                 name == GL_VIEWPORT ? "GL_VIEWPORT" : "GL_SCISSOR_BOX", rect[0], rect[1], rect[2], rect[3]);
        return;
    }
    if (*Original) (*Original)(name, data);
    reportWindow(name, data);
}
template<decltype(&glGetFloatv)* Original>
void getFloat(GLenum name, GLfloat* data) {
    GLint rect[4];
    if (data && !passThrough() && raster.query(name, rect)) {
        for (int i = 0; i < 4; ++i) data[i] = GLfloat(rect[i]);
        return;
    }
    if (*Original) (*Original)(name, data);
}
// Single-sample copy of a multisampled framebuffer, for blits that must be
// scaled into the window: a multisample resolve cannot change the size.
struct ResolveTarget { GLuint framebuffer = 0, renderbuffer = 0; GLint width = 0, height = 0; GLenum format = 0; };
std::mutex resolveMutex;
std::map<EGLContext, ResolveTarget> resolveTargets;
GLenum readColorFormat(GLint read) {
    GLint buffer = GL_COLOR_ATTACHMENT0, type = GL_NONE, name = 0, format = 0;
    glGetIntegerv(GL_READ_BUFFER, &buffer);
    if (read == 0 || buffer == GL_NONE) return GL_RGBA8;
    glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, GLenum(buffer), GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type);
    glGetFramebufferAttachmentParameteriv(GL_READ_FRAMEBUFFER, GLenum(buffer), GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &name);
    if (type != GL_RENDERBUFFER || name <= 0) return GL_RGBA8;
    GLint previous = 0;
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &previous);
    glBindRenderbuffer(GL_RENDERBUFFER, GLuint(name));
    glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_INTERNAL_FORMAT, &format);
    glBindRenderbuffer(GL_RENDERBUFFER, GLuint(previous));
    return format ? GLenum(format) : GL_RGBA8;
}
// The game blits a frame drawn at the display size into a window rendered at
// a reduced size: like its viewport, the window side of the blit is scaled.
// Without this only the bottom-left part of the frame would be shown.
template<decltype(&glBlitFramebuffer)* Original>
void blitFramebuffer(GLint sx0, GLint sy0, GLint sx1, GLint sy1, GLint dx0, GLint dy0, GLint dx1, GLint dy1,
                     GLbitfield mask, GLenum filter) {
    const auto original = *Original;
    if (!original) return;
    rgt::RasterSize size{};
    if (passThrough() || !rasterSize(size) || size.width <= 0 || size.height <= 0 ||
        size.sourceWidth <= 0 || size.sourceHeight <= 0) {
        original(sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, mask, filter);
        return;
    }
    GLint draw = 0, read = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    // A rectangle within the reduced window already uses its real size.
    auto beyond = [&](GLint x0, GLint y0, GLint x1, GLint y1) {
        return std::max(x0, x1) > size.width || std::max(y0, y1) > size.height;
    };
    const bool scaleDraw = draw == 0 && beyond(dx0, dy0, dx1, dy1);
    const bool scaleRead = read == 0 && beyond(sx0, sy0, sx1, sy1);
    if (!scaleDraw && !scaleRead) {
        original(sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, mask, filter);
        return;
    }
    const double fx = double(size.width) / size.sourceWidth, fy = double(size.height) / size.sourceHeight;
    auto x = [fx](GLint v) { return GLint(std::lround(v * fx)); };
    auto y = [fy](GLint v) { return GLint(std::lround(v * fy)); };
    if (scaleRead) { sx0 = x(sx0); sx1 = x(sx1); sy0 = y(sy0); sy1 = y(sy1); }
    if (scaleDraw) { dx0 = x(dx0); dx1 = x(dx1); dy0 = y(dy0); dy1 = y(dy1); }
    // Depth and stencil can only be blitted with nearest filtering.
    if (mask & (GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT)) filter = GL_NEAREST;
    const bool sameSize = std::abs(sx1 - sx0) == std::abs(dx1 - dx0) && std::abs(sy1 - sy0) == std::abs(dy1 - dy0);
    // The bindings themselves, where the game was told 0 for the redirect.
    const GLuint drawName = draw == 0 ? redirectFramebuffer : GLuint(draw);
    const GLuint readName = read == 0 ? redirectFramebuffer : GLuint(read);
    internalRendering = true;
    GLint samples = 0;
    if (!sameSize && read != 0) {
        // SAMPLE_BUFFERS describes the draw framebuffer.
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, readName);
        glGetIntegerv(GL_SAMPLE_BUFFERS, &samples);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawName);
    }
    if (samples <= 0 || mask != GL_COLOR_BUFFER_BIT || !raster.currentContext) {
        original(sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, mask, filter);
        internalRendering = false;
        return;
    }
    // Resolve at the game's coordinates first, then scale the resolved copy.
    const GLint width = std::max(sx0, sx1), height = std::max(sy0, sy1);
    const GLenum format = readColorFormat(read);
    std::lock_guard<std::mutex> lock(resolveMutex);
    auto& target = resolveTargets[raster.currentContext()];
    if (!target.framebuffer || target.width < width || target.height < height || target.format != format) {
        GLint previous = 0;
        glGetIntegerv(GL_RENDERBUFFER_BINDING, &previous);
        if (!target.framebuffer) glGenFramebuffers(1, &target.framebuffer);
        if (!target.renderbuffer) glGenRenderbuffers(1, &target.renderbuffer);
        target.width = std::max(width, target.width);
        target.height = std::max(height, target.height);
        target.format = format;
        glBindRenderbuffer(GL_RENDERBUFFER, target.renderbuffer);
        glRenderbufferStorage(GL_RENDERBUFFER, format, target.width, target.height);
        glBindRenderbuffer(GL_RENDERBUFFER, GLuint(previous));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target.framebuffer);
        glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, target.renderbuffer);
    }
    const GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
    if (scissor) glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target.framebuffer);
    original(sx0, sy0, sx1, sy1, sx0, sy0, sx1, sy1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    if (scissor) glEnable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, target.framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawName);
    original(sx0, sy0, sx1, sy1, dx0, dy0, dx1, dy1, mask, filter);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, readName);
    internalRendering = false;
}
EGLBoolean contextDestroyed(EGLDisplay display, EGLContext context) {
    if (fgv2::onPresenterThread()) return destroyContext(display, context);
    virtual_blur::releaseContext(context);
    {
        // Its GL objects go with the context.
        std::lock_guard<std::mutex> lock(resolveMutex);
        resolveTargets.erase(context);
    }
    forgetDeletedRedirect();
    EGLBoolean result = destroyContext(display, context);
    if (result) raster.forget(context);
    return result;
}
EGLBoolean queriedEgl(EGLDisplay d,EGLSurface s,EGLint attribute,EGLint* value){
    EGLBoolean result=queryEgl(d,s,attribute,value);
    if(result&&value&&attribute==EGL_BUFFER_AGE_EXT&&!fgv2::onPresenterThread()){
        // Post-processed frames replace the whole buffer, so no earlier
        // contents may be reused. The upscaler also overwrites the render region.
        if(virtual_blur::enabled()||virtual_blur::frameBlendEnabled()||virtual_blur::colorCorrectionEnabled()||
           virtual_blur::antiAliasing()!=virtual_blur::AntiAliasOff)*value=0;
        else if(requestedWidth.load()>0){
            auto window=findEgl(d,s);
            if(window&&window->upscale.load())*value=0;
        }
    }
    // A redirect resized by the game reports its new size from the next frame
    // on; the game checks it at once, as it does on its own window.
    if (result && value && (attribute == EGL_WIDTH || attribute == EGL_HEIGHT) && !passThrough()) {
        if (auto window = findEgl(d, s)) {
            if (window->upscale.load() && window->width > 0 && window->height > 0) {
                // The upscaled window keeps its full-size buffer, but the game
                // must size its render targets for the reduced resolution, as
                // it does without the upscaler. Otherwise it renders at the
                // display size and only its final draw is reduced.
                *value = attribute == EGL_WIDTH ? window->width : window->height;
            } else if (window->frameGen) {
                const int w = window->gameWidth.load(), h = window->gameHeight.load();
                if (w > 0 && h > 0) *value = attribute == EGL_WIDTH ? w : h;
                if (sizeLog()) __android_log_print(ANDROID_LOG_INFO, "VirtualFrameGen",
                    "Game queried surface %s: %d", attribute == EGL_WIDTH ? "width" : "height", *value);
            }
        }
    }
    return result;
}
int32_t changedGeometry(ANativeWindow* window, int32_t width, int32_t height, int32_t format) {
    // The presenter sizes the real window itself.
    if (fgv2::onPresenterThread()) return geometry(window, width, height, format);
    std::lock_guard<std::mutex> lock(registry);
    auto resize = [&](const std::shared_ptr<Window>& tracked, int32_t& result) {
        if (tracked->native != window) return false;
        // A redirected game resizes the buffers it renders into, never the
        // window the presenter owns.
        if (tracked->frameGen) {
            result = tracked->targetGeometry(tracked->width > 0 ? tracked->width : width,
                                             tracked->width > 0 ? tracked->height : height, format);
            if (tracked->width <= 0 && result == 0) {
                const bool reset = width <= 0 || height <= 0;
                tracked->gameWidth = reset ? 0 : width;
                tracked->gameHeight = reset ? 0 : height;
                rememberGameSize(window, width, height);
            }
            return true;
        }
        if (tracked->width <= 0) return false;
        if (tracked->fullBuffers()) result = geometry(window, tracked->sourceWidth, tracked->sourceHeight, format);
        else result = geometry(window, tracked->width, tracked->height, format);
        return true;
    };
    int32_t result = 0;
    for (const auto& entry : eglWindows) if (resize(entry.second, result)) {
        if (sizeLog()) __android_log_print(ANDROID_LOG_INFO, "VirtualFrameGen",
            "Game set %dx%d on its surface window %p (result %d)", width, height, window, result);
        return result;
    }
    for (const auto& entry : vkWindows) if (resize(entry.second, result)) return result;
    result = geometry(window, width, height, format);
    if (fgv2::multiplier() > 1) {
        // Set between two redirected surfaces: the next redirect starts at it.
        if (result == 0) rememberGameSize(window, width, height);
        // Set through another handle of the window the game renders to: with
        // a single redirect, it is that one.
        std::shared_ptr<Window> only;
        int redirects = 0;
        for (const auto& entry : eglWindows)
            if (entry.second->frameGen && !entry.second->width) { only = entry.second; ++redirects; }
        for (const auto& entry : vkWindows)
            if (entry.second->frameGen && !entry.second->width) { only = entry.second; ++redirects; }
        if (redirects == 1 && result == 0) {
            only->targetGeometry(width, height, format);
            const bool reset = width <= 0 || height <= 0;
            only->gameWidth = reset ? 0 : width;
            only->gameHeight = reset ? 0 : height;
        }
        if (sizeLog()) __android_log_print(ANDROID_LOG_INFO, "VirtualFrameGen",
            "Game set %dx%d on window %p (redirects %d, result %d)", width, height, window, redirects, result);
    }
    return result;
}
template<class Call> EGLSurface created(EGLDisplay display, EGLConfig config, ANativeWindow* window, Call call) {
    if (!window || fgv2::onPresenterThread()) return call(window);
    nextLiveConfigCheckNs = 0;
    refreshLiveConfig();
    auto tracked = std::make_shared<Window>(window, !onHwuiRenderThread());
    tracked->eglConfig = config;
    EGLint visual = 0;
    if (!eglGetConfigAttrib(display, config, EGL_NATIVE_VISUAL_ID, &visual) || visual <= 0)
        visual = WINDOW_FORMAT_RGBA_8888;
    tracked->redirectFormat = visual;
    // Frame generation must be on when the surface is created; the level
    // and on/off then apply live.
    if (fgv2::multiplier() > 1) tracked->startFrameGen();
    tracked->apply();
    EGLSurface surface = EGL_NO_SURFACE;
    if (tracked->frameGen) {
        surface = call(fgv2::sessionWindow(tracked->frameGen));
        if (surface == EGL_NO_SURFACE) {
            __android_log_print(ANDROID_LOG_WARN, "VirtualFrameGen",
                "EGL surface on the redirect failed (0x%x); presenting directly", eglGetError());
            fgv2::destroySession(tracked->frameGen);
            tracked->syncUpscale();
            tracked->apply();
        }
    }
    if (surface == EGL_NO_SURFACE) surface = call(window);
    if (surface != EGL_NO_SURFACE) {
        tracked->apply();
        std::lock_guard<std::mutex> lock(registry);
        eglWindows[{display, surface}] = tracked;
        DIAG("EGL window surface owner=%s engine=%s window=%dx%d (as created) buffer=%dx%d resolution=%dx%d",
             surfaceOwner(), engineName(), tracked->sourceWidth, tracked->sourceHeight,
             tracked->bufferWidth(), tracked->bufferHeight(), tracked->width, tracked->height);
        __android_log_print(ANDROID_LOG_INFO, "VirtualRender", "EGL window buffer requested=%dx%d render=%dx%d upscaler=%d frameGen=%d window=%p game=%dx%d",
                            tracked->bufferWidth(), tracked->bufferHeight(), tracked->width, tracked->height,
                            tracked->frameGen ? tracked->outputScale().mode : tracked->upscale.load() ? upscalerMode.load() : 0, tracked->frameGen ? 1 : 0, window,
                            tracked->gameWidth.load(), tracked->gameHeight.load());
    } else {
        fgv2::destroySession(tracked->frameGen);
    }
    return surface;
}
EGLSurface createdEgl(EGLDisplay d, EGLConfig c, EGLNativeWindowType w, const EGLint* a) {
    c = virtual_msaa::config(d, c);
    return created(d, c, w, [&](ANativeWindow* target) { return createEgl(d, c, target, a); });
}
EGLSurface createdPlatform(EGLDisplay d, EGLConfig c, void* w, const EGLAttrib* a) {
    c = virtual_msaa::config(d, c);
    return created(d, c, static_cast<ANativeWindow*>(w),
                   [&](ANativeWindow* target) { return createPlatform(d, c, target ? target : w, a); });
}
EGLSurface createdPlatformExt(EGLDisplay d, EGLConfig c, void* w, const EGLint* a) {
    c = virtual_msaa::config(d, c);
    return created(d, c, static_cast<ANativeWindow*>(w),
                   [&](ANativeWindow* target) { return createPlatformExt(d, c, target ? target : w, a); });
}
EGLBoolean destroyedEgl(EGLDisplay d, EGLSurface s) {
    if (fgv2::onPresenterThread()) return destroyEgl(d, s);
    auto window = findEgl(d, s);
    std::unique_lock<std::mutex> renderLock;
    if (window) renderLock = std::unique_lock<std::mutex>(window->renderMutex);
    if (!destroyEgl(d, s)) return EGL_FALSE;
    if (window) {
        window->displayTimestampsEnabled = false;
        disableEglDisplayMetric(window, d, s);
        // The game no longer renders into the redirect: stop presenting.
        fgv2::destroySession(window->frameGen);
    }
    virtual_blur::releaseSurface(d, s);
    forgetDeletedRedirect();
    std::lock_guard<std::mutex> lock(registry);
    eglWindows.erase({d, s});
    eglPacers.erase({d, s});
    requestedSwapIntervals.erase({d, s});
    uncappedEglSurfaces.erase({d, s});
    return EGL_TRUE;
}
thread_local bool swapping = false;
// Whether the system asks for |window|'s buffers rotated 90 degrees (a
// landscape surface on a portrait panel): drivers may then store them
// pre-rotated. Unknown counts as rotated.
bool rotatedWindow(ANativeWindow* window) {
    using Query = int (*)(const ANativeWindow*, int, int*);
    static Query query = [] {
        void* library = dlopen("libnativewindow.so", RTLD_NOW | RTLD_NOLOAD);
        if (!library) library = dlopen("libnativewindow.so", RTLD_NOW);
        return library ? reinterpret_cast<Query>(dlsym(library, "ANativeWindow_query")) : nullptr;
    }();
    constexpr int kTransformHint = 8;  // NATIVE_WINDOW_TRANSFORM_HINT
    constexpr int kRotate90 = 0x04;    // NATIVE_WINDOW_TRANSFORM_ROT_90
    int hint = 0;
    if (!query || query(window, kTransformHint, &hint) != 0) return true;
    return (hint & kRotate90) != 0;
}

template<class Call> EGLBoolean swapped(EGLDisplay d, EGLSurface s, Call call) {
    if (swapping || fgv2::onPresenterThread()) return call(false);
    // The game's frame ends here; what the engine draws from here on is not the game's.
    rgt::render_tap::frameEnd("egl");
    rgt::render_tap::Mute tapMute;
    refreshLiveConfig();
    auto window = findEgl(d, s);
    if (window && !window->gameWindow) {
        window->followWindowSize();
        // Reduced ones are redrawn whole: their damage is in the window's own pixels.
        if (window->overGame()) return call(window->width > 0);
    }
    swapping = true;
    std::unique_lock<std::mutex> renderLock;
    if (window) renderLock = std::unique_lock<std::mutex>(window->renderMutex);

    // Upscale first (anti-aliasing runs on its smaller input): color correction and motion
    // blur then work on the full-size image. Frame generation works on the game's own
    // size and upscales what it shows.
    bool upscaled = false;
    if (window && window->upscale.load() && eglGetCurrentDisplay() == d &&
        eglGetCurrentSurface(EGL_DRAW) == s && eglGetCurrentContext() != EGL_NO_CONTEXT) {
        internalRendering = true;
        upscaled = virtual_blur::drawUpscaleGles(d, s, window->width, window->height, window->upscaleMode.load(),
                                                            rotatedWindow(window->native));
        internalRendering = false;
        if (!upscaled) window->stopUpscale("upscale pass unavailable");
    }
    if (window) {
        window->syncUpscale();
        window->followWindowSize();
    }

    std::shared_ptr<Pacer> fallbackPacer;
    Pacer* pacer = window ? &window->pacer : nullptr;
    if (window) {
        window->apply();
    } else if (s != EGL_NO_SURFACE) {
        std::lock_guard<std::mutex> lock(registry);
        auto& entry = eglPacers[{d, s}];
        if (!entry) entry = std::make_shared<Pacer>();
        fallbackPacer = entry;
        pacer = fallbackPacer.get();
    }

    // With frame generation, motion blur and frame blending apply to what
    // the presenter shows (presenterEffects): on the game's frames they
    // would smear the images the motion is estimated from. Color correction
    // is part of the presenter's own draws (fgv2::setColorCorrection).
    const bool outputEffects = !(window && window->frameGen);
    const bool blur = outputEffects && virtual_blur::enabled();
    const bool frameBlend = outputEffects && virtual_blur::frameBlendEnabled();
    const bool colorCorrection = outputEffects && virtual_blur::colorCorrectionEnabled();
    const bool antiAlias = !upscaled && virtual_blur::antiAliasing() != virtual_blur::AntiAliasOff;
    const bool sameReadAndDraw = (blur || frameBlend || colorCorrection || antiAlias) && eglGetCurrentDisplay() == d &&
        eglGetCurrentSurface(EGL_DRAW) == s && eglGetCurrentSurface(EGL_READ) == s;
    const EGLContext context = sameReadAndDraw ? eglGetCurrentContext() : EGL_NO_CONTEXT;
    const bool scaledWindow = window && window->width > 0 && window->height > 0;

    // The real-frame cap. Frame generation paces its own output.
    if (pacer) pacer->wait();
    const bool holds = lowLatency.load() && window && window->gameWindow && eglGetCurrentContext() != EGL_NO_CONTEXT;
    if (holds) {
        if (!pacer->marks) pacer->marks = std::make_unique<rgt::GlesMarks>(d);
        pacer->handing(*pacer->marks, 0);
    }
    applyEglSwapInterval(d, s);
    if (context != EGL_NO_CONTEXT) {
        // Without a known window, assume it may be stored rotated.
        const bool rotated = window ? rotatedWindow(window->native) : true;
        internalRendering = true;
        if (antiAlias) virtual_blur::drawAntiAliasGles(d, s, rotated);
        if (frameBlend) virtual_blur::drawFrameBlendGles(d, s, rotated);
        if (blur) virtual_blur::drawGles(d, s);
        // Last, as the presenter and Vulkan have it: the effects before it see the game's own colors.
        if (colorCorrection) virtual_blur::drawColorCorrectionGles(d, s, rotated);
        internalRendering = false;
    }

    EGLBoolean result;
    if (window && window->frameGen) {
        // The frame goes to the presenter; the window's display metric does not apply.
        disableEglDisplayMetric(window, d, s);
        const auto session = window->frameGen;
        const int64_t swapStart = nowNs();
        result = call(sameReadAndDraw || scaledWindow);
        renderLock.unlock();
        if (result) {
            fgv2::sourceQueued(session);
            fgv2::sourceWaits(session, 0, nowNs() - swapStart);
        }
    } else {
        if (!enableEglDisplayMetric(window, d, s)) disableEglDisplayMetric(window, d, s);
        result = swapWithDisplayMetric(window, d, s, [&] { return call(sameReadAndDraw || scaledWindow); });
    }
    if (result) recordFps(false);
    // The upscaler switched on or off, or the render size changed, with this frame.
    if (window && requestedWidth.load() > 0 && eglGetCurrentDisplay() == d && eglGetCurrentSurface(EGL_DRAW) == s &&
        eglGetCurrentContext() != EGL_NO_CONTEXT)
        syncRedirect(d, s, window);
    if (holds && result) pacer->hold(*pacer->marks);
    else if (pacer && pacer->marks) pacer->release();
    swapping = false;
    // The swap worked: no error of the engine's own queries may be left for the
    // caller. Android's UI renderer aborts the app on one.
    if (result) eglGetError();
    return result;
}

EGLBoolean swappedEgl(EGLDisplay d, EGLSurface s) {
    return swapped(d, s, [&](bool) { return swapEgl(d, s); });
}
template<class Swap>
EGLBoolean swappedWithDamage(EGLDisplay d, EGLSurface s, const EGLint* rects, EGLint count, Swap swap) {
    return swapped(d, s, [&](bool fullDamage) {
        EGLint full[4] = {};
        // The real buffer size: the game is told a reduced one while upscaling.
        auto query = queryEgl ? queryEgl : eglQuerySurface;
        if (fullDamage && query(d, s, EGL_WIDTH, &full[2]) &&
            query(d, s, EGL_HEIGHT, &full[3]) && full[2] > 0 && full[3] > 0) {
            return swap(d, s, full, 1);
        }
        return swap(d, s, rects, count);
    });
}
EGLBoolean damagedKhr(EGLDisplay d, EGLSurface s, const EGLint* rects, EGLint count) {
    return swappedWithDamage(d, s, rects, count, swapDamageKhr);
}
EGLBoolean damagedExt(EGLDisplay d, EGLSurface s, const EGLint* rects, EGLint count) {
    return swappedWithDamage(d, s, rects, count, swapDamageExt);
}
VkResult createdVk(VkInstance instance, const VkAndroidSurfaceCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSurfaceKHR* surface) {
    if (!info || !info->window || !surface) return createVk(instance, info, allocator, surface);
    nextLiveConfigCheckNs = 0;
    refreshLiveConfig();
    // HWUI can render with Vulkan too; only game windows are upscaled.
    auto window = std::make_shared<Window>(info->window, !onHwuiRenderThread(), true);
    DIAG("Render API: Vulkan surface owner=%s engine=%s window=%dx%d resolution=%dx%d",
         surfaceOwner(), engineName(), window->sourceWidth, window->sourceHeight, window->width, window->height);
    // Same rule as EGL: generation has to be on when the surface is created.
    if (fgv2::multiplier() > 1) window->startFrameGen();
    window->apply();
    VkResult result = VK_ERROR_INITIALIZATION_FAILED;
    if (window->frameGen) {
        VkAndroidSurfaceCreateInfoKHR redirected = *info;
        redirected.window = fgv2::sessionWindow(window->frameGen);
        result = createVk(instance, &redirected, allocator, surface);
        if (result != VK_SUCCESS) {
            __android_log_print(ANDROID_LOG_WARN, "VirtualFrameGen",
                "Vulkan surface on the redirect failed (%d); presenting directly", result);
            fgv2::destroySession(window->frameGen);
            window->syncUpscale();
            window->apply();
        }
    }
    if (!window->frameGen) result = createVk(instance, info, allocator, surface);
    if (result == VK_SUCCESS) {
        window->apply();
        std::lock_guard<std::mutex> lock(registry);
        vkWindows[*surface] = window;
    }
    return result;
}
void destroyedVk(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks* allocator) {
    destroyVk(instance, surface, allocator);
    std::shared_ptr<Window> window;
    {
        std::lock_guard<std::mutex> lock(registry);
        auto found = vkWindows.find(surface);
        if (found != vkWindows.end()) {
            window = found->second;
            vkWindows.erase(found);
        }
    }
    if (window) fgv2::destroySession(window->frameGen);
}
std::atomic<int> loggedVkExtents{0};
VkResult queriedVk(VkPhysicalDevice device, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR* out) {
    auto window = findVk(surface);
    if (window) window->apply();
    VkResult result = capsVk(device, surface, out);
    if (result == VK_SUCCESS && out && window && window->gameWindow && loggedVkExtents.fetch_add(1) < 2)
        DIAG("Vulkan surface extent reported to the game %ux%u (window %dx%d, resolution %dx%d)",
             out->currentExtent.width, out->currentExtent.height, window->sourceWidth, window->sourceHeight,
             window->width, window->height);
    return result;
}
VkResult queried2Vk(VkPhysicalDevice device, const VkPhysicalDeviceSurfaceInfo2KHR* info, VkSurfaceCapabilities2KHR* out) {
    auto window = info ? findVk(info->surface) : nullptr;
    if (window) window->apply();
    return caps2Vk(device, info, out);
}
VkResult swapchainCreated(VkDevice device, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSwapchainKHR* out) {
    // Never rewrite an app's swapchain extent after it has allocated matching render targets.
    // Geometry is applied before capabilities queries so the renderer chooses the actual size.
    // An upscaled window asks for full-size images; the game still renders
    // the reduced extent it chose, into their top-left corner.
    auto window = info ? findVk(info->surface) : nullptr;
    const VkExtent2D upscaleTo = window ? window->fullVkExtent(info->imageExtent) : VkExtent2D{0, 0};
    bool upscaled = false;
    VkResult result = virtual_blur::createSwapchain(device, info, allocator, out, swapchainVk, upscaleTo, &upscaled);
    if (result == VK_SUCCESS && window && window->gameWindow && window->width > 0)
        observeGameSpace(int(info->imageExtent.width), int(info->imageExtent.height),
                         window->width, window->height, window->sourceWidth, window->sourceHeight, "Vulkan swapchain");
    if (result == VK_SUCCESS && info && out) {
        std::lock_guard<std::mutex> lock(registry);
        if (window && (window->frameGen || !window->gameWindow)) vkSwapchains[*out] = window;
        else vkSwapchains.erase(*out);
        if (window && window->upscaleEligible) vkUpscaleTargets[*out] = {window, upscaled};
        else vkUpscaleTargets.erase(*out);
    }
    if (info) DIAG("Vulkan swapchain owner=%s engine=%s game extent=%ux%u images=%ux%u window=%dx%d resolution=%dx%d format=%d result=%d",
        surfaceOwner(), engineName(), info->imageExtent.width, info->imageExtent.height,
        upscaled ? upscaleTo.width : info->imageExtent.width, upscaled ? upscaleTo.height : info->imageExtent.height,
        window ? window->sourceWidth : 0, window ? window->sourceHeight : 0,
        window ? window->width : 0, window ? window->height : 0, int(info->imageFormat), result);
    if (info) __android_log_print(ANDROID_LOG_INFO, "VirtualRender", "Vulkan swapchain actual=%ux%u images=%ux%u result=%d",
        info->imageExtent.width, info->imageExtent.height,
        upscaled ? upscaleTo.width : info->imageExtent.width, upscaled ? upscaleTo.height : info->imageExtent.height, result);
    return result;
}
VkResult acquiredVk(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore, VkFence fence,
                    uint32_t* index) {
    const int64_t start = nowNs();
    const VkResult result = acquireVk(device, swapchain, timeout, semaphore, fence, index);
    lastAcquireNs = nowNs() - start;
    return result;
}

VkResult presentedVk(VkQueue queue, const VkPresentInfoKHR* info) {
    rgt::render_tap::frameEnd("vulkan");
    rgt::render_tap::Mute tapMute;
    const int64_t presentStart = nowNs();
    refreshLiveConfig();
    std::shared_ptr<Pacer> pacer;
    bool overGame = false;
    {
        std::lock_guard<std::mutex> lock(registry);
        overGame = info && info->swapchainCount > 0;
        for (uint32_t i = 0; overGame && i < info->swapchainCount; ++i) {
            auto found = vkSwapchains.find(info->pSwapchains[i]);
            auto window = found == vkSwapchains.end() ? nullptr : found->second.lock();
            overGame = window && window->overGame();
        }
        auto& entry = vkPacers[queue];
        if (!entry) entry = std::make_shared<Pacer>();
        pacer = entry;
    }
    if (overGame) return presentVk(queue, info);
    pacer->wait();
    const bool holds = lowLatency.load() && !onHwuiRenderThread();
    virtual_blur::VulkanMarks marks(queue);
    if (holds) pacer->handing(marks, lastAcquireNs);
    if (info) rgt::scene_tap::presenting(*info, nowNs());
    rgt::scene_tap::Internal sceneInternal;
    // A swapchain created full size keeps its pass when the upscaler is turned
    // off: Off then blits bilinearly, as the compositor would.
    // Frame generation shows these frames itself, with the output effects.
    bool frameGenerated = false;
    {
        std::lock_guard<std::mutex> lock(registry);
        for (uint32_t i = 0; info && i < info->swapchainCount; ++i) {
            auto found = vkSwapchains.find(info->pSwapchains[i]);
            if (found == vkSwapchains.end()) continue;
            auto window = found->second.lock();
            if (window && window->frameGen) frameGenerated = true;
        }
    }
    VkResult result = virtual_blur::present(queue, info, presentVk, upscalerMode.load(), !frameGenerated);
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) return result;
    recordFps(false);
    // Follow the live upscaler setting. A swapchain whose size no longer
    // matches it is reported suboptimal, so the game recreates it at the
    // size the surface now asks for.
    std::vector<std::pair<std::shared_ptr<Window>, bool>> upscaleTargets;
    {
        std::lock_guard<std::mutex> lock(registry);
        for (uint32_t i = 0; info && i < info->swapchainCount; ++i) {
            auto found = vkUpscaleTargets.find(info->pSwapchains[i]);
            if (found == vkUpscaleTargets.end()) continue;
            if (auto window = found->second.window.lock()) upscaleTargets.emplace_back(window, found->second.upscaled);
        }
    }
    for (const auto& target : upscaleTargets) {
        const bool before = target.first->upscale.load();
        target.first->syncUpscale();
        const bool after = target.first->upscale.load();
        if (before != after && after != target.second && result == VK_SUCCESS) {
            result = VK_SUBOPTIMAL_KHR;
            if (info->pResults && info->swapchainCount == 1) info->pResults[0] = result;
        }
    }
    // Redirected swapchains present into the reader: wait for the presenter
    // to take the frame, as the display queue would.
    std::vector<std::shared_ptr<fgv2::Session>> sessions;
    {
        std::lock_guard<std::mutex> lock(registry);
        for (uint32_t i = 0; info && i < info->swapchainCount; ++i) {
            auto found = vkSwapchains.find(info->pSwapchains[i]);
            if (found == vkSwapchains.end()) continue;
            auto window = found->second.lock();
            if (window && window->frameGen) sessions.push_back(window->frameGen);
        }
    }
    const int64_t presentNs = nowNs() - presentStart;
    for (const auto& session : sessions) {
        fgv2::sourceQueued(session);
        fgv2::sourceWaits(session, lastAcquireNs, presentNs);
    }
    lastAcquireNs = 0;
    if (holds) pacer->hold(marks);
    else pacer->release();
    return result;
}
template<class Function> void hook(void* lib, const char* name, void* replacement, Function& original) {
    void* symbol = lib ? dlsym(lib, name) : nullptr;
    if (!symbol) return;
    int result = rgt::engine::hookFunction(symbol, replacement, reinterpret_cast<void**>(&original));
    if (result) original = nullptr;
    __android_log_print(result ? ANDROID_LOG_WARN : ANDROID_LOG_INFO, "VirtualRender",
                        "Hook %s target=%p replacement=%p original=%p result=%d",
                        name, symbol, replacement, reinterpret_cast<void *>(original), result);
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
        RESOLVE("glBlitFramebuffer", blitGl, blitFramebuffer<&blitGl>);
        RESOLVE("glGetIntegerv", getIntegerGl, getInteger<&getIntegerGl>);
        RESOLVE("glGetFloatv", getFloatGl, getFloat<&getFloatGl>);
        RESOLVE("glDrawBuffers", drawBuffersGl, drawBuffers<&drawBuffersGl>);
        RESOLVE("glReadBuffer", readBufferGl, readBuffer<&readBufferGl>);
        RESOLVE("glInvalidateFramebuffer", invalidateGl, invalidateFramebuffer<&invalidateGl>);
        RESOLVE("glDiscardFramebufferEXT", discardGl, invalidateFramebuffer<&discardGl>);
        RESOLVE("glGetFramebufferAttachmentParameteriv", attachmentGl, attachmentParameter<&attachmentGl>);
    }
    RESOLVE("vkCreateAndroidSurfaceKHR", createVk, createdVk);
    RESOLVE("vkDestroySurfaceKHR", destroyVk, destroyedVk);
    RESOLVE("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", capsVk, queriedVk);
    RESOLVE("vkGetPhysicalDeviceSurfaceCapabilities2KHR", caps2Vk, queried2Vk);
    RESOLVE("vkCreateSwapchainKHR", swapchainVk, swapchainCreated);
    RESOLVE("vkQueuePresentKHR", presentVk, presentedVk);
    RESOLVE("vkAcquireNextImageKHR", acquireVk, acquiredVk);
#undef RESOLVE
    if (void* texture = virtual_texture::route(name, resolved)) return texture;
    if (void* msaa = virtual_msaa::route(name, resolved)) return msaa;
    void* routed = virtual_blur::routeVulkan(name, resolved);
    // Functions no engine feature claims get RenderTap's wrapper (when it is on).
    return routed == resolved ? rgt::scene_tap::route(name, rgt::render_tap::route(name, resolved)) : routed;
}

void installVirtualRasterHooks();

namespace rgt::engine {
void setFpsPublisher(FpsPublisher publisher) { fpsPublisher = publisher; }

void setDisplayMaxRefreshRate(float fps) {
    physicalMaxRefreshRate = std::isfinite(fps) && fps > 0.f && fps <= 1000.f ? fps : 0.f;
}

void setScreen(int width, int height, float fps) {
    requestedWidth = width > 0 && width <= 16384 && height > 0 && height <= 16384 ? width : 0;
    requestedHeight = requestedWidth ? height : 0;
    interval = std::isfinite(fps) && fps > 0 && fps <= 1000 ? int64_t(std::ceil(1000000000.0 / fps)) : 0;
    bypassVsync = false;
    configuredDisplayRate = 0.f;
    nextLiveConfigCheckNs = 0;
    refreshLiveConfig();
    if (requestedWidth || interval) installVirtualPresentationHooks();
    // The presentation hooks may already be in place from the live config,
    // installed before this resolution was known.
    if (requestedWidth && installed) installVirtualRasterHooks();
}

void setWindowSize(int width, int height) {
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384) return;
    realDisplayWidth = width;
    realDisplayHeight = height;
    DIAG("Real display %dx%d; reduced windows are shown at this size", width, height);
}

void setAndroidUiReduced(bool reduced) { androidUiReduced = reduced; }

long long presentedFrames() { return presentedFrameCount.load(std::memory_order_relaxed); }

void touchScale(float out[2]) {
    out[0] = touchScaleX.load();
    out[1] = touchScaleY.load();
}

bool lowLatencyWanted() { return lowLatency.load(); }

void setUpscaler(int mode) {
    upscalerMode = mode > virtual_blur::UpscaleOff && mode <= virtual_blur::UpscaleNearest ? mode : int(virtual_blur::UpscaleOff);
}

void applyConfigText(const std::string& text) {
    std::istringstream input(text);
    applyConfig(input);
}

#if RGT_HAS_LIVE_CONFIG_FILE
void setLiveConfigPath(const std::string& path) {
    liveConfigPath = path;
    {
        // Read once, before the hooks go in (motion blur in the profile
        // installs them while the profile is applied).
        std::ifstream input(path);
        std::stringstream profile;
        profile << input.rdbuf();
        rgt::render_tap::configure(rgt::render_tap::optionsFromProfile(profile.str()));
        rgt::scene_tap::configure(rgt::scene_tap::wantedBy(profile.str()));
    }
    nextLiveConfigCheckNs = 0;
    refreshLiveConfig();
    installVirtualPresentationHooks();
}
#endif

void installHooks() { installVirtualPresentationHooks(); }

void startFrameGenerationOutput() {
    fgv2::setGeneratedFrameCallback(recordGeneratedFrame);
    fgv2::setOutputEffects(presenterEffects, presenterEffectsRelease);
}

void recordNativeFrame() { recordFps(false); }
}  // namespace rgt::engine

void initializeVirtualShortHooks() {
#if defined(__aarch64__)
    // The hardened Dobby archive requires a four-byte entry patch for every
    // ARM64 inline hook, not only Vulkan. Its near allocator no longer uses
    // destructive MAP_FIXED mappings. Enable it before any hook is installed.
    static std::once_flag once;
    std::call_once(once, [] {
        dobby_enable_near_branch_trampoline();
        __android_log_print(ANDROID_LOG_INFO, "VirtualRender",
                            "ARM64 short-branch trampoline enabled before native hooks");
    });
#endif
}

// GL hooks that keep the game's coordinates while it rasterizes into a reduced
// window. Installed once a resolution is configured, which can be after the
// presentation hooks: the live config path installs those first.
void installVirtualRasterHooks() {
    static std::once_flag once;
    std::call_once(once, [] {
        void* egl = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
        void* gl = dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL);
        raster.currentContext = reinterpret_cast<decltype(raster.currentContext)>(dlsym(egl, "eglGetCurrentContext"));
        currentDisplay = reinterpret_cast<decltype(currentDisplay)>(dlsym(egl, "eglGetCurrentDisplay"));
        currentSurface = reinterpret_cast<decltype(currentSurface)>(dlsym(egl, "eglGetCurrentSurface"));
        // Read the real binding: the hooked glGetIntegerv may replace a viewport query.
        // The redirect counts as the window.
        raster.getInteger = [](GLenum name, GLint* data) {
            rawInteger(name, data);
            if (name == GL_FRAMEBUFFER_BINDING && redirectFramebuffer && GLuint(*data) == redirectFramebuffer) *data = 0;
        };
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
        hook(gl, "glBlitFramebuffer", reinterpret_cast<void*>(blitFramebuffer<&blitGl>), blitGl);
        hook(gl3, "glBlitFramebuffer", reinterpret_cast<void*>(blitFramebuffer<&blitGl3>), blitGl3);
        // Hooked already where the profile names a GPU; both then share the hook.
        if (!chainGlGetIntegerv(2, getInteger<&getIntegerGl>, &getIntegerGl))
            hook(gl, "glGetIntegerv", reinterpret_cast<void*>(getInteger<&getIntegerGl>), getIntegerGl);
        if (!chainGlGetIntegerv(1, getInteger<&getIntegerGl1>, &getIntegerGl1))
            hook(gl1, "glGetIntegerv", reinterpret_cast<void*>(getInteger<&getIntegerGl1>), getIntegerGl1);
        if (!chainGlGetIntegerv(3, getInteger<&getIntegerGl3>, &getIntegerGl3))
            hook(gl3, "glGetIntegerv", reinterpret_cast<void*>(getInteger<&getIntegerGl3>), getIntegerGl3);
        hook(gl, "glGetFloatv", reinterpret_cast<void*>(getFloat<&getFloatGl>), getFloatGl);
        hook(gl1, "glGetFloatv", reinterpret_cast<void*>(getFloat<&getFloatGl1>), getFloatGl1);
        hook(gl3, "glGetFloatv", reinterpret_cast<void*>(getFloat<&getFloatGl3>), getFloatGl3);
        // The window's names for its buffers, while the upscale redirect stands in for it.
        hook(gl, "glDrawBuffers", reinterpret_cast<void*>(drawBuffers<&drawBuffersGl>), drawBuffersGl);
        hook(gl3, "glDrawBuffers", reinterpret_cast<void*>(drawBuffers<&drawBuffersGl3>), drawBuffersGl3);
        hook(gl, "glReadBuffer", reinterpret_cast<void*>(readBuffer<&readBufferGl>), readBufferGl);
        hook(gl3, "glReadBuffer", reinterpret_cast<void*>(readBuffer<&readBufferGl3>), readBufferGl3);
        hook(gl, "glInvalidateFramebuffer", reinterpret_cast<void*>(invalidateFramebuffer<&invalidateGl>), invalidateGl);
        hook(gl3, "glInvalidateFramebuffer", reinterpret_cast<void*>(invalidateFramebuffer<&invalidateGl3>), invalidateGl3);
        hook(gl, "glDiscardFramebufferEXT", reinterpret_cast<void*>(invalidateFramebuffer<&discardGl>), discardGl);
        hook(gl, "glGetFramebufferAttachmentParameteriv", reinterpret_cast<void*>(attachmentParameter<&attachmentGl>), attachmentGl);
        hook(gl3, "glGetFramebufferAttachmentParameteriv", reinterpret_cast<void*>(attachmentParameter<&attachmentGl3>), attachmentGl3);
        void* libc = dlopen("libc.so", RTLD_NOW | RTLD_NOLOAD);
        hook(libc, "setenv", reinterpret_cast<void*>(setEnvironment), setenvOriginal);
        __android_log_print(ANDROID_LOG_INFO, "VirtualRender", "Raster hooks enabled resolution=%dx%d",
                            requestedWidth.load(), requestedHeight.load());
    });
}

void installVirtualPresentationHooks() {
    initializeVirtualShortHooks();
    if(installed)return;
    installed = true;
    // One engine per process. A game that bundles its own copy of the engine
    // would hook the same functions twice and redirect every surface twice.
    // The marker is process-wide (shared by every copy of this code).
    if (getenv("RGT_ENGINE_HOOKED")) {
        __android_log_print(ANDROID_LOG_WARN, "VirtualRender", "Presentation hooks already installed by another engine copy; skipping");
        return;
    }
    setenv("RGT_ENGINE_HOOKED", "1", 1);
    fgv2::setGeneratedFrameCallback(recordGeneratedFrame);
    fgv2::setOutputEffects(presenterEffects, presenterEffectsRelease);
    void* android = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    hook(android, "ANativeWindow_setBuffersGeometry", reinterpret_cast<void*>(changedGeometry), geometry);
    hook(android, "AInputQueue_getEvent", reinterpret_cast<void*>(gotInputEvent), inputQueueGetEvent);

    hook(android, "AInputQueue_finishEvent", reinterpret_cast<void*>(finishedInputEvent), inputQueueFinishEvent);
    hook(android, "AMotionEvent_getX", reinterpret_cast<void*>(gotMotionX), motionX);
    hook(android, "AMotionEvent_getY", reinterpret_cast<void*>(gotMotionY), motionY);
    hook(android, "AMotionEvent_getRawX", reinterpret_cast<void*>(gotMotionRawX), motionRawX);
    hook(android, "AMotionEvent_getRawY", reinterpret_cast<void*>(gotMotionRawY), motionRawY);
    hook(android, "AMotionEvent_getHistoricalX", reinterpret_cast<void*>(gotHistoricalX), motionHistoricalX);
    hook(android, "AMotionEvent_getHistoricalY", reinterpret_cast<void*>(gotHistoricalY), motionHistoricalY);
    hook(android, "AMotionEvent_getHistoricalRawX", reinterpret_cast<void*>(gotHistoricalRawX), motionHistoricalRawX);
    hook(android, "AMotionEvent_getHistoricalRawY", reinterpret_cast<void*>(gotHistoricalRawY), motionHistoricalRawY);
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
        presentationTimeAndroid = reinterpret_cast<PFNEGLPRESENTATIONTIMEANDROIDPROC>(
            getProcAddress("eglPresentationTimeANDROID"));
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
    if (requestedWidth.load() > 0) installVirtualRasterHooks();
    void* vk = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    hook(vk, "vkCreateAndroidSurfaceKHR", reinterpret_cast<void*>(createdVk), createVk);
    hook(vk, "vkDestroySurfaceKHR", reinterpret_cast<void*>(destroyedVk), destroyVk);
    hook(vk, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR", reinterpret_cast<void*>(queriedVk), capsVk);
    hook(vk, "vkGetPhysicalDeviceSurfaceCapabilities2KHR", reinterpret_cast<void*>(queried2Vk), caps2Vk);
    hook(vk, "vkCreateSwapchainKHR", reinterpret_cast<void*>(swapchainCreated), swapchainVk);
    hook(vk, "vkQueuePresentKHR", reinterpret_cast<void*>(presentedVk), presentVk);
    hook(vk, "vkAcquireNextImageKHR", reinterpret_cast<void*>(acquiredVk), acquireVk);
    // Device, queue and swapchain tracking must precede the NativeActivity,
    // including sessions that enable frame generation after the game starts.
    virtual_blur::installVulkan();
    installVirtualGraphicsResolvers();
    // SceneTap comes after the engine's hooks and before RenderTap, which goes
    // behind both: a function has one hook and a chain of originals.
    rgt::scene_tap::installVulkan(&rgt::render_tap::engineOriginal);
    // Last, so every engine hook is in place and RenderTap leaves those alone.
    rgt::render_tap::setMutePredicate(&fgv2::onPresenterThread);
    rgt::render_tap::install();
    virtual_msaa::chainVulkan([](const char* name, void* original) {
        return rgt::scene_tap::behind(name, rgt::render_tap::engineOriginal(name, original));
    });
    swapchainVk = reinterpret_cast<decltype(swapchainVk)>(
        rgt::render_tap::engineOriginal("vkCreateSwapchainKHR", reinterpret_cast<void*>(swapchainVk)));
    __android_log_print(ANDROID_LOG_INFO, "VirtualRender", "Presentation hooks enabled resolution=%dx%d", requestedWidth.load(), requestedHeight.load());
    DIAG("Hooks ready resolution=%dx%d engine so far=%s", requestedWidth.load(), requestedHeight.load(), engineName());
}
