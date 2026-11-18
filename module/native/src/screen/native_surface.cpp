#include <sys/types.h>
#include "screen.h"
#include "../settings.h"
#include "../log.h"
#include "zygisk.hpp"
#include <android/native_window_jni.h>
#include <dlfcn.h>
#include <algorithm>
#include <atomic>

namespace rtx::screen {
namespace {
using Callback = void (*)(JNIEnv *, jobject, jlong, jobject);
using Changed = void (*)(JNIEnv *, jobject, jlong, jobject, jint, jint, jint);
Callback created = nullptr, redraw = nullptr;
Changed changed = nullptr;
struct WindowApi {
    decltype(&ANativeWindow_fromSurface) fromSurface = nullptr;
    decltype(&ANativeWindow_setBuffersGeometry) geometry = nullptr;
    decltype(&ANativeWindow_release) release = nullptr;
    decltype(&ANativeWindow_getFormat) format = nullptr;
    using SetFrameRate = int32_t (*)(ANativeWindow *, float, int8_t);
    SetFrameRate frameRate = nullptr;
    WindowApi() {
        void *library = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        if (!library) { RTX_WARN("[ScreenResolution] native window library unavailable: %s", dlerror()); return; }
        fromSurface = reinterpret_cast<decltype(fromSurface)>(dlsym(library, "ANativeWindow_fromSurface"));
        geometry = reinterpret_cast<decltype(geometry)>(dlsym(library, "ANativeWindow_setBuffersGeometry"));
        release = reinterpret_cast<decltype(release)>(dlsym(library, "ANativeWindow_release"));
        format = reinterpret_cast<decltype(format)>(dlsym(library, "ANativeWindow_getFormat"));
        frameRate = reinterpret_cast<SetFrameRate>(dlsym(library, "ANativeWindow_setFrameRate"));
    }
};
int rotation(JNIEnv *env, jobject activity) {
    int result = 0;
    if (env->PushLocalFrame(16) != JNI_OK) { env->ExceptionClear(); return result; }
    auto query = [&]() {
        jclass type = env->GetObjectClass(activity);
        if (!type || env->ExceptionCheck()) return;
        jmethodID getManager = env->GetMethodID(type, "getWindowManager", "()Landroid/view/WindowManager;");
        if (!getManager || env->ExceptionCheck()) return;
        jobject manager = env->CallObjectMethod(activity, getManager);
        if (!manager || env->ExceptionCheck()) return;
        jclass managerType = env->GetObjectClass(manager);
        if (!managerType || env->ExceptionCheck()) return;
        jmethodID getDisplay = env->GetMethodID(managerType, "getDefaultDisplay", "()Landroid/view/Display;");
        if (!getDisplay || env->ExceptionCheck()) return;
        jobject display = env->CallObjectMethod(manager, getDisplay);
        if (!display || env->ExceptionCheck()) return;
        jclass displayType = env->GetObjectClass(display);
        if (!displayType || env->ExceptionCheck()) return;
        jmethodID getRotation = env->GetMethodID(displayType, "getRotation", "()I");
        if (getRotation && !env->ExceptionCheck()) result = env->CallIntMethod(display, getRotation);
    };
    query();
    if (env->ExceptionCheck()) { env->ExceptionClear(); result = 0; }
    env->PopLocalFrame(nullptr);
    return result;
}
bool resize(JNIEnv *env, jobject activity, jobject surface, const char *event, jint &width, jint &height) {
    if (!surface) return false;
    static WindowApi api;
    if (!api.fromSurface || !api.geometry || !api.release) return false;
    const auto &s = settings().screen;
    if (s.fields & Resolution) {
        width = s.width; height = s.height;
        if (rotation(env, activity) & 1) std::swap(width, height);
    }
    ANativeWindow *window = api.fromSurface(env, surface);
    if (env->ExceptionCheck()) { env->ExceptionClear(); if (window) api.release(window); return false; }
    if (!window) return false;
    if (s.fields & Fps) {
        if (api.frameRate) {
            int result = api.frameRate(window, s.fps, 0);
            RTX_INFO("[ScreenFPS] NativeActivity %s requestedHz=%.2f result=%d; actual refresh depends on hardware and system policy", event, s.fps, result);
        } else {
            static std::atomic<bool> warned{false};
            if (!warned.exchange(true)) RTX_WARN("[ScreenFPS] native frame-rate request unavailable; requires Android 11 or newer");
        }
    }
    int format = api.format ? api.format(window) : 0;
    int result = (s.fields & Resolution) ? api.geometry(window, width, height, format > 0 ? format : 0) : -1;
    api.release(window);
    if (s.fields & Resolution) RTX_INFO("[ScreenResolution] NativeActivity %s buffer=%dx%d requestResult=%d", event, width, height, result);
    return result == 0;
}
void onCreated(JNIEnv *env, jobject activity, jlong handle, jobject surface) {
    jint width = 0, height = 0;
    (void)resize(env, activity, surface, "created", width, height);
    if (created) created(env, activity, handle, surface);
}
void onChanged(JNIEnv *env, jobject activity, jlong handle, jobject surface, jint format, jint width, jint height) {
    jint requestedWidth = width, requestedHeight = height;
    bool applied = resize(env, activity, surface, "changed", requestedWidth, requestedHeight);
    if (changed) changed(env, activity, handle, surface, format, applied ? requestedWidth : width, applied ? requestedHeight : height);
}
void onRedraw(JNIEnv *env, jobject activity, jlong handle, jobject surface) {
    jint width = 0, height = 0;
    (void)resize(env, activity, surface, "redraw", width, height);
    if (redraw) redraw(env, activity, handle, surface);
}
}
bool installNativeSurfaceHooks(zygisk::Api *api, JNIEnv *env) {
    if (!(settings().screen.fields & (Resolution | Fps))) return false;
    JNINativeMethod methods[] = {
        {const_cast<char *>("onSurfaceCreatedNative"), const_cast<char *>("(JLandroid/view/Surface;)V"), reinterpret_cast<void *>(onCreated)},
        {const_cast<char *>("onSurfaceChangedNative"), const_cast<char *>("(JLandroid/view/Surface;III)V"), reinterpret_cast<void *>(onChanged)},
        {const_cast<char *>("onSurfaceRedrawNeededNative"), const_cast<char *>("(JLandroid/view/Surface;)V"), reinterpret_cast<void *>(onRedraw)}
    };
    api->hookJniNativeMethods(env, "android/app/NativeActivity", methods, 3);
    if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
    created = methods[0].fnPtr == reinterpret_cast<void *>(onCreated) ? nullptr : reinterpret_cast<Callback>(methods[0].fnPtr);
    changed = methods[1].fnPtr == reinterpret_cast<void *>(onChanged) ? nullptr : reinterpret_cast<Changed>(methods[1].fnPtr);
    redraw = methods[2].fnPtr == reinterpret_cast<void *>(onRedraw) ? nullptr : reinterpret_cast<Callback>(methods[2].fnPtr);
    RTX_INFO("[ScreenResolution] NativeActivity bridge created=%d changed=%d redraw=%d", created != nullptr, changed != nullptr, redraw != nullptr);
    return created || changed || redraw;
}
}
