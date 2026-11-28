#pragma once
#include <android/native_window.h>
#include <atomic>
#include <memory>
#include <mutex>

namespace rtx::screen {
struct RenderWindow {
    ANativeWindow *handle;
    int width, height;
    int sourceWidth, sourceHeight;
    std::mutex mutex;
    std::atomic<bool> resetLogged{false};
    int lastResult = 1;
    RenderWindow(ANativeWindow *window, int width, int height);
    ~RenderWindow();
    bool apply(const char *stage);
};
std::shared_ptr<RenderWindow> trackRenderWindow(ANativeWindow *window);
void registerRenderWindowHooks();
}
