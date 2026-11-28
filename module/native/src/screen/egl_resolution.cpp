#include "render_resolution.h"
#include "render_window.h"
#include "../settings.h"
#include "../hooks.h"
#include "../log.h"
#include "GlesRaster.h"
#ifdef RTX_FRAME_GENERATION
#include "../lsfg/gles.h"
#endif
#include <EGL/eglext.h>
#include <map>

namespace rtx::screen {
namespace {
Original<decltype(&eglCreateWindowSurface)> create;
Original<PFNEGLCREATEPLATFORMWINDOWSURFACEPROC> platform;
Original<PFNEGLCREATEPLATFORMWINDOWSURFACEEXTPROC> platformExt;
Original<decltype(&eglDestroySurface)> destroy;
Original<decltype(&eglMakeCurrent)> makeCurrent;
Original<decltype(&eglTerminate)> terminate;
Original<decltype(&eglDestroyContext)> destroyContext;
Original<decltype(&glViewport)> viewportOriginal;
Original<decltype(&glScissor)> scissorOriginal;
Original<decltype(&glBindFramebuffer)> bindOriginal;
Original<decltype(&glViewport)> viewportGl1, viewportGl3;
Original<decltype(&glScissor)> scissorGl1, scissorGl3;
Original<decltype(&glBindFramebuffer)> bindGl3;
rgt::GlesRaster raster;
#ifdef RTX_FRAME_GENERATION
Original<decltype(&eglQuerySurface)> queryOriginal;
Original<PFNEGLSETDAMAGEREGIONKHRPROC> setDamage;
#endif
decltype(&eglQuerySurface) query = nullptr;
struct State {
    std::shared_ptr<RenderWindow> window;
    std::atomic<unsigned> swaps{0};
    std::mutex mutex;
    EGLint lastWidth = -1, lastHeight = -1;
    explicit State(std::shared_ptr<RenderWindow> value) : window(std::move(value)) {}
};
using Key = std::pair<EGLDisplay, EGLSurface>;
std::mutex registry;
std::map<Key, std::shared_ptr<State>> surfaces;
std::shared_ptr<State> lookup(EGLDisplay display, EGLSurface surface) {
    std::lock_guard<std::mutex> lock(registry);
    auto found = surfaces.find({display, surface});
    return found == surfaces.end() ? nullptr : found->second;
}
bool rasterSize(rgt::RasterSize& size) {
    static auto display = reinterpret_cast<decltype(&eglGetCurrentDisplay)>(findSymbol("libEGL.so", "eglGetCurrentDisplay"));
    static auto surface = reinterpret_cast<decltype(&eglGetCurrentSurface)>(findSymbol("libEGL.so", "eglGetCurrentSurface"));
    if (!display || !surface) return false;
    auto state = lookup(display(), surface(EGL_DRAW));
    if (!state) return false;
    auto window = state->window;
    std::lock_guard<std::mutex> lock(window->mutex);
    size = {window->sourceWidth, window->sourceHeight, window->width, window->height};
    return true;
}
void viewport(GLint x, GLint y, GLsizei w, GLsizei h) { if (viewportOriginal.get()) raster.viewport(x, y, w, h); }
void scissor(GLint x, GLint y, GLsizei w, GLsizei h) { if (scissorOriginal.get()) raster.scissor(x, y, w, h); }
void bindFramebuffer(GLenum target, GLuint name) { if (bindOriginal.get()) raster.bind(target, name); }
void inspect(EGLDisplay display, EGLSurface surface, const std::shared_ptr<State> &state, const char *stage, bool force = false) {
    if (!state || !query) return;
    EGLint width = 0, height = 0;
    if (query(display, surface, EGL_WIDTH, &width) != EGL_TRUE || query(display, surface, EGL_HEIGHT, &height) != EGL_TRUE) return;
    std::lock_guard<std::mutex> lock(state->mutex);
    if (!force && state->lastWidth == width && state->lastHeight == height) return;
    state->lastWidth = width; state->lastHeight = height;
    std::lock_guard<std::mutex> windowLock(state->window->mutex);
    bool matches = width == state->window->width && height == state->window->height;
    RTX_INFO("[RenderSize] EGL %s actual=%dx%d requested=%dx%d matches=%d surface=%p", stage, width, height,
        state->window->width, state->window->height, matches, surface);
}
template<class Call> EGLSurface created(EGLDisplay display, ANativeWindow *window, Call &&call) {
    auto tracked = (settings().screen.fields & Resolution) ? trackRenderWindow(window) : nullptr;
    if (tracked) tracked->apply("EGL create");
    EGLSurface surface = call();
#ifdef RTX_FRAME_GENERATION
    if (surface != EGL_NO_SURFACE) lsfg::gles::createdSurface(display, surface);
#endif
    if (surface != EGL_NO_SURFACE && tracked) {
        tracked->apply("EGL created");
        auto state = std::make_shared<State>(tracked);
        {
            std::lock_guard<std::mutex> lock(registry);
            surfaces[{display, surface}] = state;
        }
        inspect(display, surface, state, "created");
    } else if (surface == EGL_NO_SURFACE) RTX_WARN("[RenderSize] EGL window surface creation failed");
    return surface;
}
EGLSurface windowCreated(EGLDisplay display, EGLConfig config, EGLNativeWindowType window, const EGLint *attributes) {
    auto original = create.get();
    return original ? created(display, window, [&] { return original(display, config, window, attributes); }) : EGL_NO_SURFACE;
}
EGLSurface platformCreated(EGLDisplay display, EGLConfig config, void *window, const EGLAttrib *attributes) {
    auto original = platform.get();
    return original ? created(display, static_cast<ANativeWindow *>(window), [&] { return original(display, config, window, attributes); }) : EGL_NO_SURFACE;
}
EGLSurface extCreated(EGLDisplay display, EGLConfig config, void *window, const EGLint *attributes) {
    auto original = platformExt.get();
    return original ? created(display, static_cast<ANativeWindow *>(window), [&] { return original(display, config, window, attributes); }) : EGL_NO_SURFACE;
}
EGLBoolean destroyed(EGLDisplay display, EGLSurface surface) {
    auto original = destroy.get();
    if (!original) return EGL_FALSE;
#ifdef RTX_FRAME_GENERATION
    lsfg::gles::retireSurface(display, surface);
#endif
    EGLBoolean result = original(display, surface);
    if (result == EGL_TRUE) {
        std::shared_ptr<State> retired;
        {
            std::lock_guard<std::mutex> lock(registry);
            auto found = surfaces.find({display, surface});
            if (found != surfaces.end()) { retired = std::move(found->second); surfaces.erase(found); }
        }
    }
    return result;
}
EGLBoolean bound(EGLDisplay display, EGLSurface draw, EGLSurface read, EGLContext context) {
    auto original = makeCurrent.get();
    if (!original) return EGL_FALSE;
    auto state = lookup(display, draw);
    if (state) state->window->apply("EGL bind");
    EGLBoolean result = original(display, draw, read, context);
    if (result == EGL_TRUE) inspect(display, draw, state, "current");
    return result;
}
EGLBoolean terminated(EGLDisplay display) {
    auto original = terminate.get();
    if (!original) return EGL_FALSE;
#ifdef RTX_FRAME_GENERATION
    lsfg::gles::retireDisplay(display);
#endif
    EGLBoolean result = original(display);
    if (result == EGL_TRUE) {
        std::map<Key, std::shared_ptr<State>> retired;
        {
            std::lock_guard<std::mutex> lock(registry);
            for (auto it = surfaces.begin(); it != surfaces.end();) {
                if (it->first.first == display) { auto found = it++; retired.insert(surfaces.extract(found)); }
                else ++it;
            }
        }
    }
    return result;
}
EGLBoolean contextDestroyed(EGLDisplay display, EGLContext context) {
#ifdef RTX_FRAME_GENERATION
    lsfg::gles::retireContext(display, context);
#endif
    auto original = destroyContext.get();
    EGLBoolean result = original ? original(display, context) : EGL_FALSE;
    if (result) raster.forget(context);
    return result;
}
#ifdef RTX_FRAME_GENERATION
EGLBoolean queried(EGLDisplay display, EGLSurface surface, EGLint name, EGLint *value) {
    auto original = queryOriginal.get();
    EGLBoolean result = original ? original(display, surface, name, value) : EGL_FALSE;
    if (result == EGL_TRUE && value && name == EGL_BUFFER_AGE_EXT && lsfg::gles::wantsBufferAgeReset(display, surface)) *value = 0;
    return result;
}
EGLBoolean damaged(EGLDisplay display, EGLSurface surface, EGLint *rectangles, EGLint count) {
    auto original = setDamage.get();
    if (!original) return EGL_FALSE;
    EGLint width = 0, height = 0;
    if (lsfg::gles::wantsBufferAgeReset(display, surface) && query &&
        query(display, surface, EGL_WIDTH, &width) && query(display, surface, EGL_HEIGHT, &height)) {
        EGLint full[] = {0, 0, width, height}; return original(display, surface, full, 1);
    }
    return original(display, surface, rectangles, count);
}
#endif

}
void observeEglSwap(EGLDisplay display, EGLSurface surface) {
    if (!(settings().screen.fields & Resolution)) return;
    auto state = lookup(display, surface);
    if (!state) return;
    unsigned count = ++state->swaps;
    if (count <= 2 || count % 240 == 0) inspect(display, surface, state, "swap", count == 1);
}
void registerEglResolutionHooks() {
    query = reinterpret_cast<decltype(query)>(findSymbol("libEGL.so", "eglQuerySurface"));
    addHook(hook("libEGL.so", "eglCreateWindowSurface", windowCreated, create));
    addHook(hook("libEGL.so", "eglCreatePlatformWindowSurface", platformCreated, platform));
    addHook(hook("libEGL.so", "eglCreatePlatformWindowSurfaceEXT", extCreated, platformExt));
    addHook(hook("libEGL.so", "eglDestroySurface", destroyed, destroy));
    addHook(hook("libEGL.so", "eglMakeCurrent", bound, makeCurrent));
    addHook(hook("libEGL.so", "eglTerminate", terminated, terminate));
    addHook(hook("libEGL.so", "eglDestroyContext", contextDestroyed, destroyContext));
    if (settings().screen.fields & Resolution) {
        raster.currentContext = reinterpret_cast<decltype(raster.currentContext)>(findSymbol("libEGL.so", "eglGetCurrentContext"));
        raster.getInteger = reinterpret_cast<decltype(raster.getInteger)>(findSymbol("libGLESv2.so", "glGetIntegerv"));
        raster.size = rasterSize;
        raster.viewportOriginal = [](GLint x, GLint y, GLsizei w, GLsizei h) { if (auto fn = viewportOriginal.get()) fn(x, y, w, h); };
        raster.scissorOriginal = [](GLint x, GLint y, GLsizei w, GLsizei h) { if (auto fn = scissorOriginal.get()) fn(x, y, w, h); };
        raster.bindOriginal = [](GLenum target, GLuint name) { if (auto fn = bindOriginal.get()) fn(target, name); };
        addHook(hook("libGLESv2.so", "glViewport", viewport, viewportOriginal));
        addHook(hook("libGLESv2.so", "glScissor", scissor, scissorOriginal));
        addHook(hook("libGLESv2.so", "glBindFramebuffer", bindFramebuffer, bindOriginal));
        addHook(hook("libGLESv1_CM.so", "glViewport", viewport, viewportGl1));
        addHook(hook("libGLESv1_CM.so", "glScissor", scissor, scissorGl1));
        addHook(hook("libGLESv3.so", "glViewport", viewport, viewportGl3));
        addHook(hook("libGLESv3.so", "glScissor", scissor, scissorGl3));
        addHook(hook("libGLESv3.so", "glBindFramebuffer", bindFramebuffer, bindGl3));
    }
#ifdef RTX_FRAME_GENERATION
    if (eglPresentationHooks()) {
        addHook(hook("libEGL.so", "eglQuerySurface", queried, queryOriginal));
        addHook(hook("libEGL.so", "eglSetDamageRegionKHR", damaged, setDamage));
    }
#endif
}
void registerRenderResolutionHooks() {
    const auto &s = settings().screen;
    if (!(s.fields & Resolution)) {
#ifdef RTX_FRAME_GENERATION
        if (eglPresentationHooks()) registerEglResolutionHooks();
#endif
        return;
    }
    RTX_INFO("[ScreenResolution] configured=%ux%u; applying geometry at renderer surface creation", s.width, s.height);
    registerRenderWindowHooks();
    registerEglResolutionHooks();
    registerVulkanResolutionHooks();
}
}
