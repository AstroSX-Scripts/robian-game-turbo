#include <sys/types.h>
#include "resolution.h"
#include "config.h"
#include "hooks.h"
#include "zygisk.hpp"
#include <android/log.h>
#include <android/native_window_jni.h>
#include <vulkan/vulkan.h>

namespace {
constexpr const char *kTag = "RTX_SPOOF_ZN";
constexpr int kWidth = rtx::config::width;
constexpr int kHeight = rtx::config::height;
using SurfaceCallback = void (*)(JNIEnv *, jobject, jlong, jobject);
using SurfaceChangedCallback = void (*)(JNIEnv *, jobject, jlong, jobject, jint, jint, jint);
SurfaceCallback originalCreated = nullptr;
SurfaceChangedCallback originalChanged = nullptr;
SurfaceCallback originalRedraw = nullptr;
rtx::Original<PFN_vkCreateSwapchainKHR> originalSwapchain;

bool requestNativeSize(JNIEnv *env, jobject surface, const char *event) {
    if (!surface) return false;
    ANativeWindow *window = ANativeWindow_fromSurface(env, surface);
    if (!window) {
        __android_log_print(ANDROID_LOG_WARN, kTag, "[NativeSurface] %s: no native window", event);
        return false;
    }
    // This sets the user buffer dimensions and SCALE_TO_WINDOW. Android's
    // Vulkan WSI reads those dimensions via NATIVE_WINDOW_DEFAULT_WIDTH/HEIGHT.
    // Do not replace the holder's setFixedSize: TakenSurfaceHolder rejects it.
    int result = ANativeWindow_setBuffersGeometry(window, kWidth, kHeight, 0);
    ANativeWindow_release(window);
    __android_log_print(result ? ANDROID_LOG_WARN : ANDROID_LOG_INFO, kTag,
        "[NativeSurface] %s: requested buffer=100x100 result=%d", event, result);
    return result == 0;
}

void surfaceCreated(JNIEnv *env, jobject activity, jlong handle, jobject surface) {
    (void)requestNativeSize(env, surface, "created");
    if (originalCreated) originalCreated(env, activity, handle, surface);
}

void surfaceChanged(JNIEnv *env, jobject activity, jlong handle, jobject surface,
                    jint format, jint width, jint height) {
    bool applied = requestNativeSize(env, surface, "changed");
    if (originalChanged) originalChanged(env, activity, handle, surface, format,
                                         applied ? kWidth : width, applied ? kHeight : height);
}

void surfaceRedraw(JNIEnv *env, jobject activity, jlong handle, jobject surface) {
    (void)requestNativeSize(env, surface, "redraw");
    if (originalRedraw) originalRedraw(env, activity, handle, surface);
}

VKAPI_ATTR VkResult VKAPI_CALL auditSwapchain(VkDevice device,
        const VkSwapchainCreateInfoKHR *info, const VkAllocationCallbacks *allocator,
        VkSwapchainKHR *swapchain) {
    auto original = originalSwapchain.get();
    VkResult result = original
        ? original(device, info, allocator, swapchain)
        : VK_ERROR_INITIALIZATION_FAILED;
    // Observe the real swapchain request/result; do not override its fields.
    if (info) {
        __android_log_print(ANDROID_LOG_INFO, kTag,
            "[RenderSize] vkCreateSwapchainKHR extent=%ux%u result=%d",
            info->imageExtent.width, info->imageExtent.height, result);
        if (result == VK_SUCCESS && info->imageExtent.width == kWidth &&
            info->imageExtent.height == kHeight) {
            __android_log_print(ANDROID_LOG_INFO, kTag,
                "[RenderSize] confirmed Vulkan swapchain=100x100");
        }
    }
    return result;
}

} // namespace

bool installNativeSurfaceHooks(zygisk::Api *api, JNIEnv *env) {
    JNINativeMethod methods[] = {
        {const_cast<char *>("onSurfaceCreatedNative"), const_cast<char *>("(JLandroid/view/Surface;)V"),
         reinterpret_cast<void *>(surfaceCreated)},
        {const_cast<char *>("onSurfaceChangedNative"), const_cast<char *>("(JLandroid/view/Surface;III)V"),
         reinterpret_cast<void *>(surfaceChanged)},
        {const_cast<char *>("onSurfaceRedrawNeededNative"), const_cast<char *>("(JLandroid/view/Surface;)V"),
         reinterpret_cast<void *>(surfaceRedraw)},
    };
    api->hookJniNativeMethods(env, "android/app/NativeActivity", methods, 3);
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
    originalCreated = reinterpret_cast<SurfaceCallback>(methods[0].fnPtr);
    originalChanged = reinterpret_cast<SurfaceChangedCallback>(methods[1].fnPtr);
    originalRedraw = reinterpret_cast<SurfaceCallback>(methods[2].fnPtr);
    __android_log_print(ANDROID_LOG_INFO, kTag,
        "[NativeSurface] NativeActivity bridge: created=%d changed=%d redraw=%d",
        originalCreated != nullptr, originalChanged != nullptr, originalRedraw != nullptr);
    return originalCreated || originalChanged || originalRedraw;
}

namespace rtx {
void registerResolutionHooks() {
    addHook(hook("libvulkan.so", "vkCreateSwapchainKHR", auditSwapchain, originalSwapchain));
}
}
