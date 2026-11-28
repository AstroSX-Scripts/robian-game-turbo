#include "render_window.h"
#include "../settings.h"
#include "../hooks.h"
#include "../log.h"
#include <dlfcn.h>
#include <map>
#include <algorithm>

namespace rtx::screen {
namespace {
using Geometry = int32_t (*)(ANativeWindow *, int32_t, int32_t, int32_t);
Original<Geometry> geometry;
struct Api {
    decltype(&ANativeWindow_acquire) acquire = nullptr;
    decltype(&ANativeWindow_release) release = nullptr;
    decltype(&ANativeWindow_getWidth) width = nullptr;
    decltype(&ANativeWindow_getHeight) height = nullptr;
    decltype(&ANativeWindow_getFormat) format = nullptr;
    Geometry geometry = nullptr;
    Api() {
        void *library = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        if (!library) return;
        acquire = reinterpret_cast<decltype(acquire)>(dlsym(library, "ANativeWindow_acquire"));
        release = reinterpret_cast<decltype(release)>(dlsym(library, "ANativeWindow_release"));
        width = reinterpret_cast<decltype(width)>(dlsym(library, "ANativeWindow_getWidth"));
        height = reinterpret_cast<decltype(height)>(dlsym(library, "ANativeWindow_getHeight"));
        format = reinterpret_cast<decltype(format)>(dlsym(library, "ANativeWindow_getFormat"));
        geometry = reinterpret_cast<Geometry>(dlsym(library, "ANativeWindow_setBuffersGeometry"));
    }
    bool valid() const { return acquire && release && width && height && format && geometry; }
};
Api &api() { static Api value; return value; }
std::mutex registry;
std::map<ANativeWindow *, std::weak_ptr<RenderWindow>> windows;
std::shared_ptr<RenderWindow> lookup(ANativeWindow *window) {
    std::lock_guard<std::mutex> lock(registry);
    auto found = windows.find(window);
    return found == windows.end() ? nullptr : found->second.lock();
}
int32_t changed(ANativeWindow *window, int32_t width, int32_t height, int32_t format) {
    auto original = geometry.get();
    if (!original) return -22;
    auto tracked = lookup(window);
    if (!tracked) return original(window, width, height, format);
    std::lock_guard<std::mutex> lock(tracked->mutex);
    if (width > 0 && height > 0 && width != height && tracked->width != tracked->height &&
        (width > height) != (tracked->width > tracked->height)) std::swap(tracked->width, tracked->height);
    if ((width != tracked->width || height != tracked->height) && !tracked->resetLogged.exchange(true))
        RTX_INFO("[ScreenResolution] renderer geometry reset %dx%d -> %dx%d format=%d", width, height, tracked->width, tracked->height, format);
    int result = original(window, tracked->width, tracked->height, format);
    if (result != tracked->lastResult) {
        RTX_INFO("[ScreenResolution] renderer geometry buffer=%dx%d result=%d", tracked->width, tracked->height, result);
        tracked->lastResult = result;
    }
    if (result) return original(window, width, height, format);
    return result;
}
}
RenderWindow::RenderWindow(ANativeWindow *window, int w, int h) : handle(window), width(w), height(h),
    sourceWidth(api().width(window)), sourceHeight(api().height(window)) { api().acquire(handle); }
RenderWindow::~RenderWindow() { api().release(handle); }
bool RenderWindow::apply(const char *stage) {
    std::lock_guard<std::mutex> lock(mutex);
    auto original = geometry.get();
    int format = api().format(handle);
    int result = (original ? original : api().geometry)(handle, width, height, format > 0 ? format : 0);
    if (result != lastResult) {
        RTX_INFO("[ScreenResolution] %s requested buffer=%dx%d result=%d", stage, width, height, result);
        lastResult = result;
    }
    return result == 0;
}
std::shared_ptr<RenderWindow> trackRenderWindow(ANativeWindow *window) {
    if (!window || !api().valid()) return nullptr;
    std::lock_guard<std::mutex> lock(registry);
    auto &entry = windows[window];
    auto found = entry.lock();
    if (found) return found;
    const auto &s = settings().screen;
    int width = s.width, height = s.height;
    int realWidth = api().width(window), realHeight = api().height(window);
    if (realWidth > 0 && realHeight > 0 && realWidth != realHeight && width != height &&
        (realWidth > realHeight) != (width > height)) std::swap(width, height);
    found = std::make_shared<RenderWindow>(window, width, height);
    entry = found;
    if (windows.size() > 64) {
        for (auto it = windows.begin(); it != windows.end();)
            if (it->second.expired()) it = windows.erase(it); else ++it;
    }
    return found;
}
void registerRenderWindowHooks() {
    if (!api().valid()) { RTX_WARN("[ScreenResolution] native window functions unavailable"); return; }
    addHook(hook("libandroid.so", "ANativeWindow_setBuffersGeometry", changed, geometry));
}
}
