#include "api.h"
#include "../../hooks.h"
#include "../../log.h"
#include "../../settings.h"
#include "../shaders.h"
#include <cstring>
#include <mutex>
#include <unistd.h>

namespace rtx::lsfg::gles {
Api &api() { static Api value; return value; }
bool extension(const char *list, const char *name) {
    if (!list) return false;
    size_t length = std::strlen(name);
    const char *at = list;
    while ((at = std::strstr(at, name))) {
        if ((at == list || at[-1] == ' ') && (!at[length] || at[length] == ' ')) return true;
        at += length;
    }
    return false;
}
bool Api::load() {
    static std::once_flag once;
    static bool ready = false;
    std::call_once(once, [&] {
        auto getProc = reinterpret_cast<decltype(&eglGetProcAddress)>(findOriginalSymbol("libEGL.so", "eglGetProcAddress"));
        auto symbol = [&](const char *library, const char *name) {
            void *value = findOriginalSymbol(library, name);
            if (!value && getProc) value = reinterpret_cast<void *>(getProc(name));
            if (!value) RTX_WARN("[LSFG.EGL] required function unavailable: %s", name);
            return value;
        };
        bool valid = true;
#define GL_LOAD(name) name = reinterpret_cast<decltype(name)>(symbol("libGLESv2.so", "gl" #name)); valid = valid && name;
        LSFG_GL(GL_LOAD)
#undef GL_LOAD
#define EGL_LOAD(name) Egl##name = reinterpret_cast<decltype(Egl##name)>(symbol("libEGL.so", "egl" #name)); valid = valid && Egl##name;
        LSFG_EGL(EGL_LOAD)
#undef EGL_LOAD
#define LOAD(slot, library, name) slot = reinterpret_cast<decltype(slot)>(symbol(library, name)); valid = valid && slot;
        if (settings().nullFg || settings().fpsOverlay || motionBlurEnabled()) { LOAD(TexImage2D, "libGLESv2.so", "glTexImage2D") }
        if (settings().fpsOverlay) { LOAD(TexSubImage2D, "libGLESv2.so", "glTexSubImage2D") }
        if (settings().nullFg || motionBlurEnabled()) {
            LOAD(Uniform2f, "libGLESv2.so", "glUniform2f")
        }
        if (motionBlurEnabled()) { LOAD(Uniform1f, "libGLESv2.so", "glUniform1f") }
        if (settings().nullFg && !nullFgFrameBlending()) {
            LOAD(GenerateMipmap, "libGLESv2.so", "glGenerateMipmap")
        }
        LOAD(CreateSync, "libEGL.so", "eglCreateSyncKHR") LOAD(DestroySync, "libEGL.so", "eglDestroySyncKHR")
        LOAD(WaitSync, "libEGL.so", "eglWaitSyncKHR")
        if (eglFrameGeneration() && !settings().nullFg && shaders()) {
        LOAD(DupFence, "libEGL.so", "eglDupNativeFenceFDANDROID")
        LOAD(ImageTarget, "libGLESv2.so", "glEGLImageTargetTexture2DOES")
        LOAD(NativeClientBuffer, "libEGL.so", "eglGetNativeClientBufferANDROID")
        LOAD(CreateImage, "libEGL.so", "eglCreateImageKHR") LOAD(DestroyImage, "libEGL.so", "eglDestroyImageKHR")
        LOAD(AllocateBuffer, "libandroid.so", "AHardwareBuffer_allocate") LOAD(ReleaseBuffer, "libandroid.so", "AHardwareBuffer_release")
        LOAD(InstanceProc, "libvulkan.so", "vkGetInstanceProcAddr") LOAD(DeviceProc, "libvulkan.so", "vkGetDeviceProcAddr")
        }
#undef LOAD
        ready = valid;
        loaded.store(valid);
    });
    return ready;
}
int exportFence(EGLDisplay display) {
    auto &a = api();
    const EGLint attributes[] = {EGL_NONE};
    EGLSyncKHR sync = a.CreateSync(display, EGL_SYNC_NATIVE_FENCE_ANDROID, attributes);
    if (sync == EGL_NO_SYNC_KHR) return -1;
    a.Flush();
    int descriptor = a.DupFence(display, sync);
    a.DestroySync(display, sync);
    return descriptor;
}
bool waitFence(EGLDisplay display, int &descriptor) {
    if (descriptor < 0) return true;
    auto &a = api();
    const EGLint attributes[] = {EGL_SYNC_NATIVE_FENCE_FD_ANDROID, descriptor, EGL_NONE};
    EGLSyncKHR sync = a.CreateSync(display, EGL_SYNC_NATIVE_FENCE_ANDROID, attributes);
    descriptor = -1;
    if (sync == EGL_NO_SYNC_KHR) return false;
    bool okay = a.WaitSync(display, sync, 0) == EGL_TRUE;
    a.DestroySync(display, sync);
    return okay;
}
EGLSyncKHR contextFence(EGLDisplay display) {
    auto &a = api(); const EGLint attributes[] = {EGL_NONE};
    EGLSyncKHR sync = a.CreateSync(display, EGL_SYNC_FENCE_KHR, attributes);
    if (sync != EGL_NO_SYNC_KHR) a.Flush();
    return sync;
}
bool waitContextFence(EGLDisplay display, EGLSyncKHR &sync) {
    if (sync == EGL_NO_SYNC_KHR) return false;
    auto &a = api(); bool okay = a.WaitSync(display, sync, 0) == EGL_TRUE;
    a.DestroySync(display, sync); sync = EGL_NO_SYNC_KHR;
    return okay;
}
}
