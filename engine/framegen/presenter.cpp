// Presenter thread of frame generation. It owns the game's real window:
// takes each frame the game queued to the AImageReader, copies it, releases
// it at once (the game never waits on interpolation work), and presents the
// in-between frames followed by the real frame on the display timeline.
#include "internal.h"
#include "switches.h"
#include "pacing.h"
#include "../scenetap/scenetap.h"
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <cstring>
#include <poll.h>
#include <string>
#include <pthread.h>
#include <sys/eventfd.h>
#include <sys/resource.h>
#include <unistd.h>

namespace fgv2 {
namespace {

constexpr int32_t kFormatPrivate = 0x22;                        // AIMAGE_FORMAT_PRIVATE
constexpr uint64_t kUsageSampled = 1ULL << 8;                   // AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE
constexpr uint64_t kUsageColorOutput = 1ULL << 9;               // AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT
// The presenter holds up to kInFlight frames whose rendering may still be
// running on the GPU and takes them in order as each finishes. The reader
// keeps two images, as before: with four, the screen turned green with
// frame generation on (Minecraft through Starling).
constexpr int32_t kReaderImages = 2;
constexpr size_t kInFlight = 2;
// Above about 250 fps the motion between two game frames is a pixel or two and a
// cross-fade replaces the optical flow, which costs more than such a game frame.
constexpr double kCrossFadePeriodNs = 4e6;
constexpr size_t kMaxImports = 8;
constexpr int64_t kMaxSourcePeriodNs = 250000000LL;
constexpr int64_t kIdleWaitNs = 100000000LL;
constexpr auto kStartWait = std::chrono::seconds(3);

bool hasExtension(const char* list, const char* name) {
    if (!list || !name) return false;
    const size_t length = std::strlen(name);
    for (const char* at = list; (at = std::strstr(at, name)) != nullptr; at += length) {
        const bool left = at == list || at[-1] == ' ';
        const bool right = at[length] == '\0' || at[length] == ' ';
        if (left && right) return true;
    }
    return false;
}

template<class T> T proc(const char* name) { return reinterpret_cast<T>(eglGetProcAddress(name)); }

}  // namespace

Session::Session(ANativeWindow* window, int width, int height)
    : window_(window), width_(width), height_(height) {
    ANativeWindow_acquire(window_);
}

void Session::setOutputScale(const OutputScale& scale) {
    const bool valid = scale.mode > 0 && scale.mode < 256 && scale.width > 0 && scale.width < 65536 &&
                       scale.height > 0 && scale.height < 65536;
    outputScale_ = valid ? uint64_t(scale.mode) | uint64_t(scale.width) << 8 | uint64_t(scale.height) << 24 : 0;
}

Session::~Session() {
    stop();
}

bool Session::start() {
    const Ndk& api = ndk();
    wakeFd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (wakeFd_ < 0) return false;
    if (api.readerNew(width_, height_, kFormatPrivate, kUsageSampled | kUsageColorOutput,
                      kReaderImages, &reader_) != 0 || !reader_) {
        reader_ = nullptr;
        FGV2_LOG(ANDROID_LOG_WARN, "AImageReader %dx%d unavailable", width_, height_);
        return false;
    }
    if (api.readerWindow(reader_, &readerWindow_) != 0 || !readerWindow_) {
        FGV2_LOG(ANDROID_LOG_WARN, "AImageReader window unavailable");
        stop();
        return false;
    }
    listener_.context = this;
    listener_.onImageAvailable = &Session::onImage;
    if (api.readerListener(reader_, &listener_) != 0) {
        FGV2_LOG(ANDROID_LOG_WARN, "AImageReader listener rejected");
        stop();
        return false;
    }
    thread_ = std::thread(&Session::run, this);
    std::unique_lock<std::mutex> lock(mutex_);
    const bool settled = started_.wait_for(lock, kStartWait, [&] { return state_ != State::Starting; });
    const bool running = settled && state_ == State::Running;
    lock.unlock();
    if (!running) {
        stop();
        return false;
    }
    FGV2_LOG(ANDROID_LOG_INFO, "Session %dx%d started", width_, height_);
    return true;
}

void Session::stop() {
    stopping_ = true;
    wake();
    if (thread_.joinable()) thread_.join();
    if (reader_) {
        ndk().readerListener(reader_, nullptr);
        ndk().readerDelete(reader_);  // also frees readerWindow_
        reader_ = nullptr;
        readerWindow_ = nullptr;
    }
    if (wakeFd_ >= 0) close(wakeFd_);
    wakeFd_ = -1;
    if (window_) {
        ANativeWindow_release(window_);
        window_ = nullptr;
    }
}

void Session::wake() {
    const uint64_t one = 1;
    if (wakeFd_ >= 0) (void)!write(wakeFd_, &one, sizeof(one));
}

void Session::onImage(void* context, AImageReader*) { static_cast<Session*>(context)->wake(); }

// Game thread, after its present returned. Never waits: the game runs at its
// own rate and the presenter takes the newest frame, skipping any it could
// not keep up with.
void Session::queued() {
    queued_.fetch_add(1);
    const int64_t now = nowNs();
    const int64_t previous = gameQueuedAt_.exchange(now);
    const double period = updatePeriod(double(gamePeriodNs_.load()), previous, now, kMaxSourcePeriodNs);
    gamePeriodNs_.store(int64_t(period));
    if (previous > 0 && now - previous < 1000000000LL) {
        const int64_t gap = now - previous;
        gameGapSumNs_.fetch_add(gap);
        gameGapCount_.fetch_add(1);
        int64_t seen = gameGapMaxNs_.load();
        while (gap > seen && !gameGapMaxNs_.compare_exchange_weak(seen, gap)) {}
    }
}

void Session::gameWaits(int64_t acquireNs, int64_t presentNs) {
    const int64_t now = nowNs();
    const int64_t last = gameLastNs_.exchange(now);
    if (last > 0 && now - last < 1000000000LL) gameIntervalNs_.fetch_add(now - last);
    gameAcquireNs_.fetch_add(acquireNs);
    gamePresentNs_.fetch_add(presentNs);
    gameFrames_.fetch_add(1);
}

void GpuTimer::init() {
    const char* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    if (!extensions || !std::strstr(extensions, "GL_EXT_disjoint_timer_query")) {
        FGV2_LOG(ANDROID_LOG_INFO, "GPU timing unavailable");
        return;
    }
    result64_ = reinterpret_cast<PFNGLGETQUERYOBJECTUI64VEXTPROC>(eglGetProcAddress("glGetQueryObjectui64vEXT"));
    if (!result64_) return;
    glGenQueries(kStages * kRing, &queries_[0][0]);
    ok_ = true;
}

void GpuTimer::release() {
    if (ok_) glDeleteQueries(kStages * kRing, &queries_[0][0]);
    ok_ = false;
}

void GpuTimer::begin(Stage stage) {
    if (!ok_ || active_) return;
    collect();
    const int slot = next_[stage];
    if (pending_[stage][slot]) return;  // still in flight: no sample this time
    glBeginQuery(GL_TIME_ELAPSED_EXT, queries_[stage][slot]);
    pending_[stage][slot] = true;
    next_[stage] = (slot + 1) % kRing;
    active_ = true;
}

void GpuTimer::end() {
    if (!active_) return;
    glEndQuery(GL_TIME_ELAPSED_EXT);
    active_ = false;
}

void GpuTimer::collect() {
    GLint disjoint = 0;
    glGetIntegerv(GL_GPU_DISJOINT_EXT, &disjoint);
    for (int stage = 0; stage < kStages; ++stage) {
        for (int slot = 0; slot < kRing; ++slot) {
            if (!pending_[stage][slot]) continue;
            GLuint available = 0;
            glGetQueryObjectuiv(queries_[stage][slot], GL_QUERY_RESULT_AVAILABLE, &available);
            if (!available) continue;
            GLuint64 elapsed = 0;
            result64_(queries_[stage][slot], GL_QUERY_RESULT, &elapsed);
            pending_[stage][slot] = false;
            if (disjoint) continue;
            const double ms = double(elapsed) / 1e6;
            sum_[stage] += ms;
            ++count_[stage];
        }
    }
}

void GpuTimer::take(double out[kStages]) {
    if (ok_ && !active_) collect();
    for (int stage = 0; stage < kStages; ++stage) {
        out[stage] = count_[stage] ? sum_[stage] / count_[stage] : -1.0;
        sum_[stage] = 0.0;
        count_[stage] = 0;
    }
}

bool Session::setupEgl() {
    display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    // Never eglTerminate this display: the game shares it.
    if (display_ == EGL_NO_DISPLAY || eglInitialize(display_, nullptr, nullptr) != EGL_TRUE) {
        FGV2_LOG(ANDROID_LOG_WARN, "EGL display unavailable");
        return false;
    }
    const char* extensions = eglQueryString(display_, EGL_EXTENSIONS);
    nativeClientBuffer_ = proc<PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC>("eglGetNativeClientBufferANDROID");
    createImage_ = proc<PFNEGLCREATEIMAGEKHRPROC>("eglCreateImageKHR");
    destroyImage_ = proc<PFNEGLDESTROYIMAGEKHRPROC>("eglDestroyImageKHR");
    imageTarget_ = proc<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>("glEGLImageTargetTexture2DOES");
    if (!hasExtension(extensions, "EGL_ANDROID_get_native_client_buffer") ||
        !hasExtension(extensions, "EGL_ANDROID_image_native_buffer") ||
        !nativeClientBuffer_ || !createImage_ || !destroyImage_ || !imageTarget_) {
        FGV2_LOG(ANDROID_LOG_WARN, "EGL cannot import hardware buffers");
        return false;
    }
    createSync_ = proc<PFNEGLCREATESYNCKHRPROC>("eglCreateSyncKHR");
    destroySync_ = proc<PFNEGLDESTROYSYNCKHRPROC>("eglDestroySyncKHR");
    waitSync_ = proc<PFNEGLWAITSYNCKHRPROC>("eglWaitSyncKHR");
    clientWaitSync_ = proc<PFNEGLCLIENTWAITSYNCKHRPROC>("eglClientWaitSyncKHR");
    dupFence_ = proc<PFNEGLDUPNATIVEFENCEFDANDROIDPROC>("eglDupNativeFenceFDANDROID");
    nativeFence_ = hasExtension(extensions, "EGL_ANDROID_native_fence_sync") &&
                   hasExtension(extensions, "EGL_KHR_wait_sync") &&
                   createSync_ && destroySync_ && waitSync_ && dupFence_;
    if (!hasExtension(extensions, "EGL_KHR_fence_sync")) clientWaitSync_ = nullptr;
    if (hasExtension(extensions, "EGL_ANDROID_presentation_time"))
        presentationTime_ = proc<PFNEGLPRESENTATIONTIMEANDROIDPROC>("eglPresentationTimeANDROID");

    if (eglBindAPI(EGL_OPENGL_ES_API) != EGL_TRUE) return false;
    const EGLint configAttributes[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
    EGLConfig configs[64];
    EGLint count = 0;
    if (eglChooseConfig(display_, configAttributes, configs, 64, &count) != EGL_TRUE || count <= 0) {
        FGV2_LOG(ANDROID_LOG_WARN, "No GLES 3 window config");
        return false;
    }
    config_ = configs[0];
    for (EGLint i = 0; i < count; ++i) {
        EGLint red = 0, green = 0, blue = 0, alpha = 0;
        eglGetConfigAttrib(display_, configs[i], EGL_RED_SIZE, &red);
        eglGetConfigAttrib(display_, configs[i], EGL_GREEN_SIZE, &green);
        eglGetConfigAttrib(display_, configs[i], EGL_BLUE_SIZE, &blue);
        eglGetConfigAttrib(display_, configs[i], EGL_ALPHA_SIZE, &alpha);
        if (red == 8 && green == 8 && blue == 8 && (alpha == 8 || alpha == 0)) {
            config_ = configs[i];
            break;
        }
    }
    // A high-priority context: the presenter's passes (under 1 ms) run
    // between the game's draws instead of after its whole frame. At medium
    // priority each swap waited for the game's frame in flight, about 22 ms
    // for Minecraft through Starling, so at most one present per game frame
    // went out and x2 halved the real frames.
    const bool priority = hasExtension(extensions, "EGL_IMG_context_priority");
    const EGLint context31[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 1,
                                EGL_CONTEXT_PRIORITY_LEVEL_IMG, EGL_CONTEXT_PRIORITY_HIGH_IMG, EGL_NONE};
    const EGLint context30[] = {EGL_CONTEXT_CLIENT_VERSION, 3,
                                EGL_CONTEXT_PRIORITY_LEVEL_IMG, EGL_CONTEXT_PRIORITY_HIGH_IMG, EGL_NONE};
    auto create = [&](const EGLint* attributes, int plainLength) {
        EGLContext context = EGL_NO_CONTEXT;
        if (priority) context = eglCreateContext(display_, config_, EGL_NO_CONTEXT, attributes);
        if (context == EGL_NO_CONTEXT) {
            EGLint plain[8] = {};
            for (int i = 0; i < plainLength; ++i) plain[i] = attributes[i];
            plain[plainLength] = EGL_NONE;
            context = eglCreateContext(display_, config_, EGL_NO_CONTEXT, plain);
        }
        return context;
    };
    context_ = create(context31, 4);
    compute_ = context_ != EGL_NO_CONTEXT;
    if (!compute_) context_ = create(context30, 2);
    if (context_ == EGL_NO_CONTEXT) {
        FGV2_LOG(ANDROID_LOG_WARN, "GLES 3 context unavailable (0x%x)", eglGetError());
        return false;
    }
    EGLint granted = EGL_CONTEXT_PRIORITY_MEDIUM_IMG;
    if (priority) eglQueryContext(display_, context_, EGL_CONTEXT_PRIORITY_LEVEL_IMG, &granted);
    FGV2_LOG(ANDROID_LOG_INFO, "GPU priority %s", granted == EGL_CONTEXT_PRIORITY_HIGH_IMG ? "high"
                                                    : granted == EGL_CONTEXT_PRIORITY_LOW_IMG ? "low" : "medium");
    sizeWindow(width_, height_);
    surface_ = eglCreateWindowSurface(display_, config_, window_, nullptr);
    if (surface_ == EGL_NO_SURFACE) {
        FGV2_LOG(ANDROID_LOG_WARN, "Cannot create the window surface (0x%x)", eglGetError());
        return false;
    }
    if (eglMakeCurrent(display_, surface_, surface_, context_) != EGL_TRUE) {
        FGV2_LOG(ANDROID_LOG_WARN, "Cannot make the presenter context current (0x%x)", eglGetError());
        return false;
    }
    // Presents never wait for the display. Android then keeps one frame
    // waiting and replaces it with the next one queued, so frames go out one
    // per refresh (Playout), never as a burst.
    eglSwapInterval(display_, 0);
    // When presents reach the display gives the vsync grid to align to.
    if (hasExtension(extensions, "EGL_ANDROID_get_frame_timestamps")) {
        nextFrameId_ = proc<PFNEGLGETNEXTFRAMEIDANDROIDPROC>("eglGetNextFrameIdANDROID");
        frameTimestamps_ = proc<PFNEGLGETFRAMETIMESTAMPSANDROIDPROC>("eglGetFrameTimestampsANDROID");
        compositorTiming_ = proc<PFNEGLGETCOMPOSITORTIMINGANDROIDPROC>("eglGetCompositorTimingANDROID");
        timestamps_ = nextFrameId_ && frameTimestamps_ &&
                      eglSurfaceAttrib(display_, surface_, EGL_TIMESTAMPS_ANDROID, EGL_TRUE) == EGL_TRUE;
    }
    frameWidth_ = width_;
    frameHeight_ = height_;
    return true;
}

void Session::teardownEgl() {
    if (display_ == EGL_NO_DISPLAY) return;
    returnScenes(true);
    if (context_ != EGL_NO_CONTEXT && eglGetCurrentContext() == context_) {
        if (auto release = outputEffectRelease()) release(display_, surface_, context_);
        timer_.release();
        sceneReader_.release();
        gpu_.release();
        dropImports();
    }
    eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (surface_ != EGL_NO_SURFACE) eglDestroySurface(display_, surface_);
    if (context_ != EGL_NO_CONTEXT) eglDestroyContext(display_, context_);
    // Hand the window back at its own size: the next session and the game
    // read it from there.
    if (window_ && surface_ != EGL_NO_SURFACE) ANativeWindow_setBuffersGeometry(window_, 0, 0, 0);
    surface_ = EGL_NO_SURFACE;
    context_ = EGL_NO_CONTEXT;
    eglReleaseThread();
}

GLuint Session::import(AHardwareBuffer* buffer) {
    for (Import& entry : imports_) {
        if (entry.buffer == buffer) {
            entry.used = ++importClock_;
            return entry.texture;
        }
    }
    EGLClientBuffer client = nativeClientBuffer_(buffer);
    if (!client) return 0;
    const EGLint attributes[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
    EGLImageKHR image = createImage_(display_, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, client, attributes);
    if (image == EGL_NO_IMAGE_KHR) {
        FGV2_LOG(ANDROID_LOG_WARN, "eglCreateImageKHR failed (0x%x)", eglGetError());
        return 0;
    }
    while (glGetError() != GL_NO_ERROR) {}
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, texture);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    imageTarget_(GL_TEXTURE_EXTERNAL_OES, static_cast<GLeglImageOES>(image));
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, 0);
    if (glGetError() != GL_NO_ERROR) {
        glDeleteTextures(1, &texture);
        destroyImage_(display_, image);
        FGV2_LOG(ANDROID_LOG_WARN, "Cannot bind a game buffer to a texture");
        return 0;
    }
    if (imports_.size() >= kMaxImports) {
        auto oldest = std::min_element(imports_.begin(), imports_.end(),
                                       [](const Import& a, const Import& b) { return a.used < b.used; });
        glDeleteTextures(1, &oldest->texture);
        destroyImage_(display_, oldest->image);
        ndk().bufferRelease(oldest->buffer);
        imports_.erase(oldest);
    }
    // The reference keeps the pointer unique for as long as it is cached.
    ndk().bufferAcquire(buffer);
    imports_.push_back({buffer, image, texture, ++importClock_});
    return texture;
}

void Session::dropImports() {
    for (Import& entry : imports_) {
        glDeleteTextures(1, &entry.texture);
        destroyImage_(display_, entry.image);
        ndk().bufferRelease(entry.buffer);
    }
    imports_.clear();
}

int Session::flushedFence() {
    if (!nativeFence_) return -1;
    EGLSyncKHR sync = createSync_(display_, EGL_SYNC_NATIVE_FENCE_ANDROID, nullptr);
    if (sync == EGL_NO_SYNC_KHR) return -1;
    glFlush();
    const int fence = dupFence_(display_, sync);
    destroySync_(display_, sync);
    return fence;
}

// Returns the buffer to the game, which can draw into it again once |fence|, the
// copy's, has signaled. Without one this waits for the copy.
void Session::releaseImage(AImage* image, int fence) {
    if (fence < 0) {
        EGLSyncKHR sync = clientWaitSync_ && createSync_ && destroySync_ ? createSync_(display_, EGL_SYNC_FENCE_KHR, nullptr) : EGL_NO_SYNC_KHR;
        if (sync != EGL_NO_SYNC_KHR) {
            clientWaitSync_(display_, sync, EGL_SYNC_FLUSH_COMMANDS_BIT_KHR, 1000000000ULL);
            destroySync_(display_, sync);
        } else {
            glFinish();
        }
    }
    ndk().imageDelete(image, fence);
}

void Session::hintFrameRate() {
    const Pacing settings = pacing();
    const float hz = settings.displayHz > 0.f ? settings.displayHz : 0.f;
    if (hz == hintedHz_ || !ndk().setFrameRate) return;
    hintedHz_ = hz;
    if (hz > 0.f) ndk().setFrameRate(window_, hz, 0);
}

bool Session::present(int64_t when, int64_t refreshNs, bool first) {
    // Effects see the frames as the display does: |when| apart, not as
    // close together as they were drawn.
    const int64_t shown = when > 0 ? when : nowNs();
    const int64_t interval = lastShown_ > 0 && shown > lastShown_ ? shown - lastShown_ : 0;
    lastShown_ = shown;
    if (upscaling_) {
        EGLint width = 0, height = 0;
        eglQuerySurface(display_, surface_, EGL_WIDTH, &width);
        eglQuerySurface(display_, surface_, EGL_HEIGHT, &height);
        gpu_.upscale(width, height);
    }
    if (auto effect = outputEffect()) {
        const int64_t effectStart = nowNs();
        effect(display_, surface_, interval);
        effectStat_.add(double(nowNs() - effectStart) / 1e6);
    }
    // Half a refresh early, so jitter cannot push the frame to the next one.
    if (when > 0 && presentationTime_) presentationTime_(display_, surface_, when - refreshNs / 2);
    if (timestamps_) {
        EGLuint64KHR id = 0;
        if (nextFrameId_(display_, surface_, &id) == EGL_TRUE) {
            pendingFrames_.push_back({id, refreshNs > 0 ? when : 0, refreshNs, first});
            while (pendingFrames_.size() > 16) pendingFrames_.pop_front();
        }
    }
    const int64_t swapStart = nowNs();
    const EGLBoolean swapped = eglSwapBuffers(display_, surface_);
    const int64_t swapTook = nowNs() - swapStart;
    swapNs_ += swapTook;
    swapStat_.add(double(swapTook) / 1e6);
    if (swapped == EGL_TRUE) return true;
    const EGLint error = eglGetError();
    if (error == EGL_BAD_SURFACE || error == EGL_BAD_NATIVE_WINDOW || error == EGL_CONTEXT_LOST) {
        surfaceLost_ = true;
        FGV2_LOG(ANDROID_LOG_WARN, "Window lost (0x%x); frames are dropped until the game recreates it", error);
    }
    return false;
}

// The hint for the display's rate is only a hint, and the rate changes while a
// game runs.
float Session::displayHz(const Pacing& settings) {
    const float asked = settings.displayHz > 0.f ? settings.displayHz : 60.f;
    if (timestamps_ && compositorTiming_ && displayRate_.due(nowNs())) {
        const EGLint name = EGL_COMPOSITE_INTERVAL_ANDROID;
        EGLnsecsANDROID interval = 0;
        const float before = displayRate_.limit(asked);
        if (compositorTiming_(display_, surface_, 1, &name, &interval) == EGL_TRUE &&
            displayRate_.found(int64_t(interval)) && displayRate_.limit(asked) != before) {
            FGV2_LOG(ANDROID_LOG_INFO, "The display runs at %.0f Hz, %.0f asked for", 1e9 / double(interval), asked);
            // Planned in refreshes of the old length.
            playout_ = Playout{};
            lead_ = Lead{};
            backlog_ = Backlog{};
            realOnly_ = RealOnly{};
            displayPhases_ = 0;
        }
    }
    return displayRate_.limit(asked);
}

void Session::pollVsync() {
    while (timestamps_ && !pendingFrames_.empty()) {
        const EGLint name = EGL_DISPLAY_PRESENT_TIME_ANDROID;
        EGLnsecsANDROID value = 0;
        const Presented& frame = pendingFrames_.front();
        if (frameTimestamps_(display_, surface_, frame.id, 1, &name, &value) != EGL_TRUE) {
            // Replaced in the queue: Android forgets such a frame.
            if (frame.target > 0) ++framesLost_;
            pendingFrames_.pop_front();
            continue;
        }
        if (value == EGL_TIMESTAMP_PENDING_ANDROID) break;
        if (value > 0) vsyncRef_ = int64_t(value);
        if (frame.target > 0) {
            const bool late = value <= 0 || int64_t(value) - frame.target > frame.refreshNs / 2;
            if (value <= 0) ++framesLost_;
            else if (late) ++framesLate_;
            else ++framesOnTime_;
            const bool pushed = backlog_.shown(frame.target, value > 0 && late, frame.refreshNs);
            if (frame.first && !pushed) playout_.firstShown(late, frame.refreshNs);
        }
        pendingFrames_.pop_front();
    }
}

// Frames of the window's own size use its default buffers, exactly as the game
// would: a fixed size stops the driver pre-rotating them for a rotated display,
// and the display hardware then shows the window black. Only scaled frames
// (resolution override) need an explicit size, which the compositor scales.
// Upscaled frames leave at the size they are upscaled to.
void Session::sizeWindow(int width, int height) {
    sizedScale_ = outputScale_.load();
    const int scaledWidth = int(sizedScale_ >> 8 & 0xffff), scaledHeight = int(sizedScale_ >> 24 & 0xffff);
    upscaling_ = (sizedScale_ & 0xff) != 0 && !upscaleFailed_ && scaledWidth >= width && scaledHeight >= height &&
                 (scaledWidth > width || scaledHeight > height);
    if (upscaling_) {
        FGV2_LOG(ANDROID_LOG_INFO, "Upscaling every shown frame, mode %d: %dx%d to %dx%d", int(sizedScale_ & 0xff),
                 width, height, scaledWidth, scaledHeight);
        width = scaledWidth;
        height = scaledHeight;
    }
    ANativeWindow_setBuffersGeometry(window_, 0, 0, 0);
    const int nativeWidth = ANativeWindow_getWidth(window_);
    const int nativeHeight = ANativeWindow_getHeight(window_);
    const bool fixed = width != nativeWidth || height != nativeHeight;
    if (fixed) ANativeWindow_setBuffersGeometry(window_, width, height, 0);
    FGV2_LOG(ANDROID_LOG_INFO, "Output %dx%d on a %dx%d window (%s buffers)", width, height, nativeWidth,
             nativeHeight, fixed ? "fixed-size" : "default");
}

// Takes every queued frame in. A frame whose rendering has not finished
// is kept until it has: a game frame finishes about 1.2 periods after its
// present (Minecraft through Starling: 29 ms at 24 ms a frame), so waiting
// for one frame at a time let the game's next one be replaced in the
// reader, and x2 showed every other game frame. Beyond kInFlight the
// oldest goes back with its acquire fence as the release fence; with the
// reader full, newer frames wait in its queue. Game frames KeepUp leaves out
// go back at once, so none that is needed gets replaced.
int Session::acquireAll() {
    const Ndk& api = ndk();
    int dropped = 0;
    for (;;) {
        AImage* image = nullptr;
        int fence = -1;
        if (api.acquireNext(reader_, &image, &fence) != 0 || !image) break;
        int64_t stamp = 0;
        api.imageTimestamp(image, &stamp);
        const int64_t last = !inflight_.empty() ? inflight_.back().stamp : next_.taken ? next_.stamp : lastStamp_;
        if (last > 0 && stamp > last && stamp - last < apartNs_) {
            api.imageDelete(image, fence);
            ++leftOut_;
            ++dropped;
            continue;
        }
        inflight_.push_back({image, fence, stamp, fence < 0 ? nowNs() : 0});
        while (inflight_.size() > kInFlight) {
            api.imageDelete(inflight_.front().image, inflight_.front().fence);
            inflight_.pop_front();
            ++dropped;
        }
    }
    return dropped;
}

void Session::takeQueued() { framesSkipped_ += uint64_t(acquireAll()); }

void Session::rest(int64_t untilNs) {
    const auto rendering = std::find_if(inflight_.begin(), inflight_.end(), [](const InFlight& frame) { return frame.readyNs == 0; });
    pollfd waits[3] = {{wakeFd_, POLLIN, 0}, {rendering != inflight_.end() ? rendering->fence : -1, POLLIN, 0}, {packedFence_, POLLIN, 0}};
    const int64_t start = nowNs(), left = std::max<int64_t>(untilNs - start, 0);
    const timespec most{time_t(left / 1000000000), long(left % 1000000000)};
    const int events = ppoll(waits, 3, &most, nullptr);
    const int64_t now = nowNs();
    waitedNs_ += now - start;
    if (events <= 0) return;
    if (waits[1].revents) rendering->readyNs = now;
    if (waits[2].revents) {
        close(packedFence_);
        packedFence_ = -1;
        gpu_.startSearch();
    }
    if (waits[0].revents) {
        uint64_t count;
        (void)!read(wakeFd_, &count, sizeof(count));
        takeQueued();
    }
}

bool Session::waitUntil(int64_t untilNs, bool motion) {
    while (!stopping_ && nowNs() < untilNs && !(motion && gpu_.searched())) {
        takeNext(true);
        if (searchAhead_) startSearch();
        rest(untilNs);
    }
    return !stopping_;
}

void Session::startSearch() {
    if (!gpu_.wantsPack()) return;
    gpu_.pack();
    packedBy(flushedFence());
}

void Session::packedBy(int fence) {
    if (packedFence_ >= 0) close(packedFence_);
    packedFence_ = fence;
    if (fence < 0) gpu_.startSearch();
}

// The frame's fence has signaled, so its capture is whole too.
// Hands the frame's depth and HUD-free picture to the generator. The capture's
// buffer goes back to the game once the GPU has read it.
void Session::takeScene(int64_t stamp) {
    returnScenes(false);
    if (!rgt::scene_tap::enabled()) return;
    rgt::scene_tap::Frame scene;
    if (!rgt::scene_tap::acquire(stamp, scene)) return;
    ++scenesTaken_;
    const bool fits = scene.width == frameWidth_ && scene.height == frameHeight_;
    if (fits) {
        SceneFrame frame;
        frame.buffer = sceneReader_.buffer(scene);
        frame.width = scene.width;
        frame.height = scene.height;
        frame.depthWord = int(scene.depthOffset / 4);
        frame.colorWord = int(scene.colorOffset / 4);
        frame.depth = int(scene.depth);
        frame.color = int(scene.color);
        frame.reversed = scene.farthest < 0.5f;
        frame.depthKnown = scene.farthest >= 0.f;
        if (gpu_.ingestScene(frame)) ++scenesUsed_;
    }
    // Once per report: it waits for the GPU. A capture that belongs to the
    // frame before looks more like that one.
    rgt::scene_tap::Probe probe, before;
    if (sceneLookedAt_ != reportAt_ && fits && gpu_.beforeNewestColor() && sceneReader_.probe(scene, gpu_.newestColor(), probe) &&
        sceneReader_.probe(scene, gpu_.beforeNewestColor(), before)) {
        sceneLookedAt_ = reportAt_;
        char text[200];
        std::snprintf(text, sizeof(text), "%dx%d, %.0f%% of it as shown (%.0f%% as the frame before), depth %.5f to %.5f, cleared to %.0f, sky or empty %.0f%%",
                      scene.width, scene.height, 100.f * probe.same, 100.f * before.same, probe.lowest, probe.highest, scene.farthest, 100.f * probe.cleared);
        sceneText_ = text;
    }
    EGLSyncKHR sync = clientWaitSync_ && createSync_ && destroySync_ ? createSync_(display_, EGL_SYNC_FENCE_KHR, nullptr) : EGL_NO_SYNC_KHR;
    if (sync == EGL_NO_SYNC_KHR) {
        glFinish();
        rgt::scene_tap::release(scene);
        return;
    }
    glFlush();
    scenesHeld_.push_back({scene, sync});
}

void Session::returnScenes(bool all) {
    if (all && !scenesHeld_.empty() && eglGetCurrentContext() == context_) glFinish();
    while (!scenesHeld_.empty()) {
        const HeldScene& held = scenesHeld_.front();
        if (!all && clientWaitSync_(display_, held.sync, 0, 0) == EGL_TIMEOUT_EXPIRED_KHR) return;
        destroySync_(display_, held.sync);
        rgt::scene_tap::release(held.scene);
        scenesHeld_.pop_front();
    }
}

void Session::takeNext(bool early) {
    const auto finished = [](InFlight& frame) {
        pollfd ready{frame.fence, POLLIN, 0};
        if (frame.readyNs == 0 && poll(&ready, 1, 0) > 0) frame.readyNs = nowNs();
        return frame.readyNs > 0;
    };
    while (!next_.taken && !inflight_.empty() && finished(inflight_.front())) {
        const InFlight frame = inflight_.front();
        // Behind the game: when this frame's refresh has passed and a later one
        // has finished too, go to that one.
        if (inflight_.size() >= 2 && playout_.missed(frame.stamp, nowNs(), period_) && finished(inflight_[1])) {
            ndk().imageDelete(frame.image, frame.fence);
            ++framesSkipped_;
        } else if (!takeIn(frame, early)) {
            return;
        }
        inflight_.pop_front();
        // A frame that found the reader full comes in now. Nothing else wakes
        // this thread for it, and the game's next one would replace it.
        takeQueued();
    }
}

// False: not now, the frame needs the pair before it to be over.
bool Session::takeIn(const InFlight& frame, bool early) {
    const Ndk& api = ndk();
    AHardwareBuffer* buffer = nullptr;
    BufferDesc description{};
    const bool known = api.imageBuffer(frame.image, &buffer) == 0 && buffer;
    if (known) api.bufferDescribe(buffer, &description);
    const int width = int(description.width), height = int(description.height);
    const bool resized = known && (width != frameWidth_ || height != frameHeight_);
    if (early && resized) return false;
    if (frame.fence >= 0) close(frame.fence);
    if (resized) {
        dropImports();  // buffers of the old size are gone
        frameWidth_ = width;
        frameHeight_ = height;
        sizeWindow(width, height);
    }
    const int64_t importStart = nowNs();
    const GLuint texture = known ? import(buffer) : 0;
    importStat_.add(double(nowNs() - importStart) / 1e6);
    if (!texture) {
        api.imageDelete(frame.image, -1);
        return true;
    }
    const int64_t submitStart = nowNs();
    timer_.begin(GpuTimer::Ingest);
    const bool copied = gpu_.prepare(texture, width, height);
    timer_.end();
    if (copied) takeScene(frame.stamp);
    // One batch of GPU work with the copy: each batch of its own takes the GPU
    // from the game once more.
    const bool packed = copied && searchAhead_ && gpu_.wantsPack();
    if (packed) gpu_.pack();
    const int fence = flushedFence();
    if (packed) packedBy(fence >= 0 ? dup(fence) : -1);
    releaseImage(frame.image, fence);
    submitNs_ += nowNs() - submitStart;
    if (!copied) return true;
    next_ = {true, frame.stamp, frame.readyNs};
    ++framesIn_;
    return true;
}

// The frame taken in and the in-between frames before it.
void Session::showNext() {
    int64_t stamp = next_.stamp;
    const int64_t readyNs = next_.readyNs;
    next_ = {};
    gpu_.advance();
    if (surfaceLost_) return;
    const int width = frameWidth_, height = frameHeight_;
    if (outputScale_.load() != sizedScale_) sizeWindow(width, height);

    // Pacing. The real-frame period comes from the frames' queue times; the
    // in-between frames are spread over it.
    const int64_t planStart = nowNs();
    const Pacing settings = pacing();
    const int64_t now = nowNs();
    if (stamp <= 0 || std::llabs(stamp - now) > 1000000000LL) stamp = now;
    const int64_t prevStamp = lastStamp_;
    period_ = updatePeriod(period_, lastStamp_, stamp, kMaxSourcePeriodNs);
    lastStamp_ = stamp;
    // The game's own rate, while it is presenting: the batch fits between
    // its frames, so the presenter is ready for the next one.
    const int64_t gamePeriod = gamePeriodNs_.load();
    if (gamePeriod > 0 && now - gameQueuedAt_.load() < kMaxSourcePeriodNs) period_ = double(gamePeriod);
    const PhasePlan plan = planPhases(settings.multiplier, period_, settings.sourceCapNs, gpu_.hasPair());
    const bool force = settings.force;
    int phases = plan.phases;
    // Output cap: the game's frames plus the in-between frames stay within
    // it; the game's own rate is never limited. More frames than the display
    // has refreshes are drawn only for a cap above its rate.
    const float displayHz = this->displayHz(settings);
    const int64_t refresh = int64_t(1e9 / double(displayHz));
    if (phases > 1) {
        capPhases_ = capPhases(capPhases_, settings.outputCapFps, period_);
        if (capPhases_ > 0) phases = std::min(phases, capPhases_);
        displayPhases_ = std::max(capPhases(displayPhases_, displayHz, period_), period_ > (displayPhases_ > 1 ? 1.15 : 1.25) * double(refresh) ? 2 : 1);
        if (phases <= 1) ++framesCapped_;
    }
    const bool beyond = settings.outputCapFps <= 0.f || settings.outputCapFps > std::max(displayHz, kDefaultCapFps);
    const int allowed = beyond ? plan.phases : std::min(plan.phases, displayPhases_);
    phases = std::min(phases, allowed);
    const bool realOnly = realOnly_.update(period_, refresh);
    if (realOnly) phases = 1;
    // A newly chosen mode starts Game first over: a new baseline of the
    // game's own rate.
    if (settings.mode != lastMode_) {
        lastMode_ = settings.mode;
        gameFirst_.reset();
    }
    // Force generation skips Game first and the load guard: the game may slow
    // down for in-between frames.
    const bool gameFirst = settings.mode == kModeGameFirst && !force;
    if (phases > 1 && gameFirst) {
        // Game first watches the game's rate against its own baseline and
        // takes the load guard's place.
        const int wanted = phases, before = gameFirst_.step, probes = gameFirst_.probes;
        const GameFirst::Plan firstPlan = gameFirst_.update(wanted, period_);
        phases = firstPlan.phases;
        if (phases <= 1) ++framesProbed_;
        if (gameFirst_.probes != probes)
            FGV2_LOG(ANDROID_LOG_INFO, "Game first: the game runs at %.1f fps without frame generation",
                     gameFirst_.baseline > 0.0 ? 1e9 / gameFirst_.baseline : 0.0);
        if (gameFirst_.step != before) {
            const GameFirst::Plan now = GameFirst::planFor(gameFirst_.step, wanted);
            FGV2_LOG(ANDROID_LOG_INFO, "Game first: game at %.1f fps (%.1f without generation), now x%d",
                     1e9 / period_, gameFirst_.baseline > 0.0 ? 1e9 / gameFirst_.baseline : 0.0, now.phases);
        }
    } else if (phases > 1 && !force) {
        const int wanted = phases, trips = loadGuard_.trips;
        phases = loadGuard_.update(phases, period_);
        if (loadGuard_.trips != trips)
            FGV2_LOG(ANDROID_LOG_INFO, "x%d slowed the game to %.1f fps: x%d for %d real frames", wanted, 1e9 / period_,
                     phases, loadGuard_.held);
    }
    // Behind the game there are only pairs too far apart to interpolate, shown
    // late.
    const uint64_t queued = queued_.load();
    const int lost = int(int64_t(queued - keepUpQueued_)) - 1 - leftOut_;
    keepUpQueued_ = queued;
    leftOut_ = 0;
    apartNs_ = realOnly ? int64_t(RealOnly::kApart * double(refresh)) : 0;
    int stride = 1, extra = 0;
    if (phases > 1) {
        const int level = keepUp_.level, each = std::min(phases, displayPhases_);
        const int highest = beyond ? KeepUp::kMostExtra : 0;
        const bool more = phases > displayPhases_;
        const bool startOver = prevStamp > 0 && keepUp_.update(lost, each, period_, highest, force, more);
        const KeepUp::Plan keep = keepUp_.plan(each, highest, force, more);
        if (keepUp_.level != level)
            FGV2_LOG(ANDROID_LOG_INFO, "Keep up: level %d, %d frames per game frame, 1 of %d game frames, %d extra a refresh%s",
                     keepUp_.level, keep.phases, keep.stride, keep.extra, keep.generate ? "" : ", real frames only");
        stride = keep.stride;
        extra = keep.extra;
        if (stride > 1) apartNs_ = int64_t((double(stride) - 0.5) * period_);
        phases = startOver || !keep.generate ? 1 : keep.phases < each ? keep.phases : phases * stride;
    }
    if (plan.phases > 1 && phases < std::min(allowed, capPhases_ > 0 ? capPhases_ : allowed)) {
        if (gameFirst) ++framesGuardCut_;
        else ++framesBudgetCut_;
    }
    pollVsync();
    planStat_.add(double(nowNs() - planStart) / 1e6);

    EGLint outputWidth = 0, outputHeight = 0;
    eglQuerySurface(display_, surface_, EGL_WIDTH, &outputWidth);
    eglQuerySurface(display_, surface_, EGL_HEIGHT, &outputHeight);
    if (!gpu_.setUpscale(upscaling_ ? int(sizedScale_ & 0xff) : 0, width, height)) {
        FGV2_LOG(ANDROID_LOG_WARN, "Upscaling unavailable; using system scaling");
        upscaleFailed_ = true;
        sizeWindow(width, height);
    }
    // Upscaled when it is presented.
    if (upscaling_ || outputWidth <= 0 || outputHeight <= 0) {
        outputWidth = width;
        outputHeight = height;
    }
    drawWidth_ = outputWidth;
    drawHeight_ = outputHeight;
    guessedNs_ = 0;

    const bool crossFade = period_ > 0.0 && period_ < kCrossFadePeriodNs;
    searchAhead_ = phases > 1 && !crossFade;
    if (phases <= 1) {
        gpu_.dropSearch();
        timer_.begin(GpuTimer::Current);
        const int64_t submitStart = nowNs();
        gpu_.drawCurrent(outputWidth, outputHeight);
        submitNs_ += nowNs() - submitStart;
        timer_.end();
        if (realOnly) {
            const int64_t target = realOnly_.next(nowNs(), vsyncRef_, refresh);
            present(target, refresh);
            waitUntil(target - refresh);
        } else {
            present(0);
        }
        playout_.restart();
        lead_ = Lead{};
        ++phaseHistogram_[1];
        return;
    }
    if (crossFade) ++framesCrossFaded_;
    gpu_.setCpuSearch(cpuSearch_.use());
    const bool onCpu = !crossFade && gpu_.canSearch();
    const auto analyze = [&] {
        timer_.begin(GpuTimer::Analyze);
        const int64_t submitStart = nowNs();
        gpu_.analyze(settings.ahead);
        submitNs_ += nowNs() - submitStart;
        timer_.end();
        if (onCpu) searchStat_.add(gpu_.searchMs());
    };
    bool found = crossFade;  // the pair's motion
    if (onCpu) {
        startSearch();
        if (gpu_.searched()) {
            analyze();
            found = true;
        }
    } else if (!crossFade) {
        gpu_.dropSearch();
        analyze();
        glFlush();  // the GPU starts while this thread waits for the first refresh
        found = true;
    }
    if (!crossFade) {
        for (float still; (still = gpu_.takeStill()) >= 0.f;) cameraMotion_.add(still, stamp);
    }
    const Playout::Batch batch = playout_.plan(prevStamp, stamp, readyNs, now, vsyncRef_, refresh);
    // Limited by the display alone, every refresh gets a frame, however many
    // this pair spans.
    const bool everyRefresh = phases >= displayPhases_ * stride;
    const int shown = everyRefresh ? batch.refreshes : std::min(phases, batch.refreshes);
    ++phaseHistogram_[std::min(shown, 16)];
    const Extras extras = Extras::plan(everyRefresh ? phases - shown : 0, shown, extra);
    lead_.plan(settings.ahead && !crossFade, cameraMotion_.at(stamp), period_, refresh, batch.refreshes);
    ++pairs_;
    pairsGuessed_ += lead_.refreshes > 0;
    leadNs_ += lead_.refreshes * refresh;
    const Slots slots(batch.refreshes, shown, lead_, refresh, stamp - prevStamp);
    for (int frame = 1; frame <= shown; ++frame) {
        const bool real = slots.real(frame);
        const int64_t target = batch.realNs - (batch.refreshes - slots.refresh(frame)) * refresh;
        if (!waitUntil(target - Playout::aheadRefreshes(refresh) * refresh)) return;
        if (!real && !found) {
            if (!waitUntil(target - refresh, true)) return;
            if (gpu_.searched()) {
                analyze();
                found = true;
            }
        }
        // Too late for its refresh: it would only replace the next one.
        if (!real && (!found || nowNs() > target - refresh)) {
            if (frame == 1) playout_.firstShown(true, refresh);
            continue;
        }
        if (!real && backlog_.skip(target)) {
            ++framesCaughtUp_;
            if (backlog_.again) playout_.startEarlier(refresh);
            continue;
        }
        // Merged frames lie evenly around their refresh's time, so its picture
        // does not move; otherwise the last one drawn is the one shown.
        const int parts = extras.frames(slots.place(frame), shown);
        const int64_t submitStart = nowNs();
        for (int part = 1; part <= parts; ++part) {
            const float offset = settings.shutter > 0.f ? settings.shutter * ((float(part) - 0.5f) / float(parts) - 0.5f)
                                                        : float(part - parts) / float(parts);
            const float t = slots.phase(frame, offset);
            timer_.begin(real ? GpuTimer::Current : GpuTimer::Phase);
            gpu_.setWeight(settings.shutter > 0.f ? 1.f / float(part) : 1.f);
            if (real) gpu_.drawCurrent(outputWidth, outputHeight);
            else if (crossFade) gpu_.drawMix(std::min(t, 1.f), outputWidth, outputHeight);
            else gpu_.drawPhase(t, outputWidth, outputHeight);
            timer_.end();
        }
        gpu_.setWeight(1.f);
        submitNs_ += nowNs() - submitStart;
        if (!present(target, refresh, frame == 1)) return;
        pollVsync();
        guessedNs_ = !real && slots.phase(frame) > 1.f ? target : 0;
        if (real) continue;
        framesGenerated_ += parts;
        for (int part = 0; part < parts; ++part) notifyGenerated();
    }
    if (!found) gpu_.dropSearch();
    if (shown <= 1 || crossFade) return;
    const bool usedCpu = cpuSearch_.use();
    cpuSearch_.pair(onCpu, found);
    if (cpuSearch_.use() != usedCpu)
        FGV2_LOG(ANDROID_LOG_INFO, usedCpu ? "Motion search: too slow on the CPU, on the GPU for %d pairs"
                                           : "Motion search: on the CPU again", cpuSearch_.resting);
    if (!onCpu) return;
    ++(found ? pairsSearched_ : pairsUnsearched_);
}

void Session::settle() {
    if (guessedNs_ == 0 || surfaceLost_ || nowNs() - guessedNs_ < Playout::kMaxPairNs) return;
    guessedNs_ = 0;
    gpu_.drawCurrent(drawWidth_, drawHeight_);
    present(0);
}

void Session::run() {
    markPresenterThread();
    pthread_setname_np(pthread_self(), "FrameGenV2");
    setpriority(PRIO_PROCESS, 0, -4);
    gpu_.onSearched([this] { wake(); });
    const bool ready = setupEgl() && gpu_.init(compute_);
    if (ready) timer_.init();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state_ = ready ? State::Running : State::Failed;
    }
    started_.notify_all();
    if (!ready) {
        teardownEgl();
        return;
    }
    FGV2_LOG(ANDROID_LOG_INFO, "Presenter ready: GLES %s, interpolation %s, fences %s, timed present %s",
             compute_ ? "3.1" : "3.0", gpu_.interpolationAvailable() ? "on" : "off",
             nativeFence_ ? "native" : "cpu", presentationTime_ ? "on" : "off");
    reportAt_ = nowNs() + 5000000000LL;
    while (!stopping_) {
        const int64_t start = nowNs();
        hintFrameRate();
        takeQueued();
        takeNext(false);
        if (!next_.taken) {
            settle();
            const bool rendering = !inflight_.empty();
            const int64_t restStart = nowNs();
            rest(restStart + kIdleWaitNs);
            if (rendering) fenceNs_ += nowNs() - restStart;
            waitedNs_ = 0;
            continue;
        }
        if (next_.stamp > 0 && next_.readyNs > next_.stamp && next_.readyNs - next_.stamp < 1000000000LL)
            readyStat_.add(double(next_.readyNs - next_.stamp) / 1e6);
        showNext();
        submitStat_.add(double(submitNs_) / 1e6);
        const int64_t now = nowNs(), busy = now - start - waitedNs_;
        submitNs_ = waitedNs_ = 0;
        busyNs_ += busy;
        busyStat_.add(double(busy) / 1e6);
        if (lastProcessStartNs_ > 0) gapStat_.add(double(start - lastProcessStartNs_) / 1e6);
        lastProcessStartNs_ = start;
        if (now >= reportAt_) {
            const double seconds = double(now - reportAt_ + 5000000000LL) / 1e9;
            const Pacing current = pacing();
            FGV2_LOG(ANDROID_LOG_INFO,
                     "real %.1f fps, generated %.1f fps, skipped %.1f fps, x%d%s%s (keep up level %d, cap %s, none under the cap %.1f fps), "
                     "display %.0f Hz",
                     framesIn_ / seconds, framesGenerated_ / seconds, framesSkipped_ / seconds, current.multiplier,
                     current.force ? " forced" : "",
                     current.ahead ? (" guessing ahead in " + std::to_string(pairs_ ? 100 * pairsGuessed_ / pairs_ : 0) + "% of pairs").c_str() : "",
                     keepUp_.level,
                     current.outputCapFps > 0.f ? std::to_string(int(current.outputCapFps)).c_str() : "off",
                     framesCapped_ / seconds,
                     displayRate_.limit(current.displayHz > 0.f ? current.displayHz : 60.f));
            FGV2_LOG(ANDROID_LOG_INFO,
                     "playout: shown on their refresh %.1f/s, late %.1f/s, never shown %.1f/s, left out to catch up %.1f/s; "
                     "%.1f ms behind the game, first frame %.1f ms after its pair, game frames drawn %.1f ms after their present",
                     framesOnTime_ / seconds, framesLate_ / seconds, framesLost_ / seconds, framesCaughtUp_ / seconds,
                     double(playout_.delayNs - (pairs_ ? leadNs_ / int64_t(pairs_) : 0)) / 1e6, double(playout_.startNs) / 1e6, readyStat_.mean());
            pairs_ = pairsGuessed_ = 0;
            leadNs_ = 0;
            readyStat_.clear();
            framesOnTime_ = framesLate_ = framesLost_ = framesCaughtUp_ = 0;
            const uint64_t queuedNow = queued_.load();
            const double presents = double(framesIn_ + framesGenerated_);
            FGV2_LOG(ANDROID_LOG_INFO,
                     "rates: game queues %.1f fps, presenter takes %.1f fps, output %.1f fps, cross-fade %.0f%% of real frames, "
                     "swap %.2f ms per present, presenter busy %.0f%%",
                     double(queuedNow - lastQueued_) / seconds, framesIn_ / seconds, presents / seconds,
                     framesIn_ > 0 ? 100.0 * double(framesCrossFaded_) / double(framesIn_) : 0.0,
                     presents > 0 ? double(swapNs_) / 1e6 / presents : 0.0,
                     100.0 * double(busyNs_) / (seconds * 1e9));
            const int64_t gapCount = gameGapCount_.exchange(0);
            const int64_t gapSum = gameGapSumNs_.exchange(0), gapMax = gameGapMaxNs_.exchange(0);
            const uint64_t queuedDelta = queuedNow - lastQueued_;
            const uint64_t unseen = queuedDelta > framesIn_ + framesSkipped_ ? queuedDelta - framesIn_ - framesSkipped_ : 0;
            FGV2_LOG(ANDROID_LOG_INFO,
                     "deep: game gap mean %.2f max %.2f ms; frames replaced in the queue %.1f/s; presenter frame "
                     "mean %.2f max %.2f ms, gap between frames mean %.2f max %.2f ms; swap mean %.2f max %.2f ms; "
                     "phases cut by budget %.1f/s by Game first %.1f/s by cap %.1f/s",
                     gapCount > 0 ? double(gapSum) / double(gapCount) / 1e6 : 0.0, double(gapMax) / 1e6,
                     double(unseen) / seconds, busyStat_.mean(), busyStat_.max, gapStat_.mean(), gapStat_.max,
                     swapStat_.mean(), swapStat_.max, framesBudgetCut_ / seconds, framesGuardCut_ / seconds,
                     framesCapped_ / seconds);
            std::string histogram;
            for (int phases = 1; phases <= 16; ++phases) {
                if (phaseHistogram_[phases] == 0) continue;
                char entry[48];
                std::snprintf(entry, sizeof(entry), " x%d%s:%.0f%%", phases, phases == 16 ? "+" : "",
                              framesIn_ > 0 ? 100.0 * double(phaseHistogram_[phases]) / double(framesIn_) : 0.0);
                histogram += entry;
            }
            FGV2_LOG(ANDROID_LOG_INFO, "deep: phases shown per real frame:%s", histogram.c_str());
            FGV2_LOG(ANDROID_LOG_INFO,
                     "cpu ms mean/max: import %.3f/%.3f, pacing %.3f/%.3f, GL submit %.3f/%.3f per real frame, "
                     "output effect %.3f/%.3f per present",
                     importStat_.mean(), importStat_.max, planStat_.mean(), planStat_.max, submitStat_.mean(),
                     submitStat_.max, effectStat_.mean(), effectStat_.max);
            if (pairsSearched_ + pairsUnsearched_ > 0)
                FGV2_LOG(ANDROID_LOG_INFO, "motion searched on the CPU: %.1f pairs/s, %.1f/s not in time, %.1f ms each, %.1f at most",
                         pairsSearched_ / seconds, pairsUnsearched_ / seconds, searchStat_.mean(), searchStat_.max);
            pairsSearched_ = pairsUnsearched_ = 0;
            searchStat_.clear();
            importStat_.clear();
            planStat_.clear();
            submitStat_.clear();
            effectStat_.clear();
            busyStat_.clear();
            swapStat_.clear();
            gapStat_.clear();
            std::fill(std::begin(phaseHistogram_), std::end(phaseHistogram_), 0);
            framesBudgetCut_ = framesGuardCut_ = 0;
            lastQueued_ = queuedNow;
            framesCrossFaded_ = 0;
            double gpu[GpuTimer::kStages];
            timer_.take(gpu);
            const int64_t gameFrames = gameFrames_.exchange(0);
            const double perGame = gameFrames > 0 ? 1e6 * double(gameFrames) : 0.0;
            const double perReal = framesIn_ > 0 ? 1e6 * double(framesIn_) : 0.0;
            FGV2_LOG(ANDROID_LOG_INFO,
                     "timing ms: game frame %.1f, game waits acquire %.1f present %.1f; presenter busy %.1f "
                     "(swaps %.1f, game frame done %.1f) per real frame; GPU ingest %.2f analyze %.2f per generated %.2f "
                     "real blit %.2f",
                     perGame > 0 ? double(gameIntervalNs_.exchange(0)) / perGame : 0.0,
                     perGame > 0 ? double(gameAcquireNs_.exchange(0)) / perGame : 0.0,
                     perGame > 0 ? double(gamePresentNs_.exchange(0)) / perGame : 0.0,
                     perReal > 0 ? double(busyNs_) / perReal : 0.0, perReal > 0 ? double(swapNs_) / perReal : 0.0,
                     perReal > 0 ? double(fenceNs_) / perReal : 0.0,
                     gpu[GpuTimer::Ingest], gpu[GpuTimer::Analyze], gpu[GpuTimer::Phase], gpu[GpuTimer::Current]);
            if (current.mode == kModeGameFirst && !current.force) {
                const GameFirst::Plan level = GameFirst::planFor(gameFirst_.step, current.multiplier);
                FGV2_LOG(ANDROID_LOG_INFO,
                         "mode Game first: baseline %.1f fps, now up to x%d, steps down %d up %d, "
                         "real frames measuring %.1f/s",
                         gameFirst_.baseline > 0.0 ? 1e9 / gameFirst_.baseline : 0.0, level.phases,
                         gameFirst_.stepsDown, gameFirst_.stepsUp, framesProbed_ / seconds);
            }
            if (rgt::scene_tap::enabled()) {
                const rgt::scene_tap::Stats scenes = rgt::scene_tap::takeStats();
                FGV2_LOG(ANDROID_LOG_INFO, "scene: captured %.1f of %.1f presents/s, matched to %.1f of %.1f frames/s, used for %.1f, no buffer free %.1f/s, recorded apart %.1f/s; %s",
                         double(scenes.captured) / seconds, double(scenes.presented) / seconds, double(scenesTaken_) / seconds,
                         framesIn_ / seconds, double(scenesUsed_) / seconds, double(scenes.noSlot) / seconds, double(scenes.apart) / seconds, sceneText_.empty() ? "nothing seen yet" : sceneText_.c_str());
                scenesTaken_ = scenesUsed_ = 0;
                sceneText_.clear();
            }
            framesProbed_ = 0;
            busyNs_ = swapNs_ = fenceNs_ = 0;
            framesIn_ = framesGenerated_ = framesSkipped_ = framesCapped_ = 0;
            reportAt_ = now + 5000000000LL;
        }
    }
    for (const InFlight& frame : inflight_) ndk().imageDelete(frame.image, frame.fence);
    inflight_.clear();
    if (packedFence_ >= 0) close(packedFence_);
    packedFence_ = -1;
    teardownEgl();
}

}  // namespace fgv2
