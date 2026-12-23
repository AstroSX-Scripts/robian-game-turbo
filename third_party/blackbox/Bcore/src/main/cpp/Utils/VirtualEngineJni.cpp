// JNI bridge from the virtual environment's NativeCore to the shared graphics
// engine in shared/native/engine. The engine itself has no JNI.
#include <jni.h>
#include <string>
#include <utility>
#include <vector>
#include "engine/Engine.h"

namespace {
std::string text(JNIEnv* env, jstring value) {
    if (!value) return {};
    const char* chars = env->GetStringUTFChars(value, nullptr);
    std::string result = chars ? chars : "";
    if (chars) env->ReleaseStringUTFChars(value, chars);
    return result;
}
}  // namespace

extern "C" {
JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualMsaa(JNIEnv*, jclass, jint samples) {
    rgt::engine::setMsaa(samples);
}

JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualTextureSettings(JNIEnv*, jclass, jfloat bias, jint filter, jint maxAnisotropy) {
    rgt::engine::setTextureSettings(bias, filter, maxAnisotropy);
}

JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualDisplayMaxRefreshRate(JNIEnv*, jclass, jfloat fps) {
    rgt::engine::setDisplayMaxRefreshRate(fps);
}

JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualScreen(JNIEnv*, jclass, jint width, jint height, jfloat fps) {
    rgt::engine::setScreen(width, height, fps);
}

JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualWindowSize(JNIEnv*, jclass, jint width, jint height) {
    rgt::engine::setWindowSize(width, height);
}

JNIEXPORT jlong JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_getVirtualPresentedFrames(JNIEnv*, jclass) {
    return rgt::engine::presentedFrames();
}

// {scaleX, scaleY} from window pixels into the game's drawing size, for Java touches.
JNIEXPORT jfloatArray JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_getVirtualTouchScale(JNIEnv* env, jclass) {
    jfloat values[2];
    rgt::engine::touchScale(values);
    jfloatArray result = env->NewFloatArray(2);
    if (result) env->SetFloatArrayRegion(result, 0, 2, values);
    return result;
}

JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_virtualTouched(JNIEnv*, jclass, jint action, jint pointer, jfloat x, jfloat y, jlong timeNs) {
    rgt::engine::touched(rgt::engine::TouchAction(action), pointer, x, y, timeNs);
}

JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualUpscaler(JNIEnv*, jclass, jint mode) {
    rgt::engine::setUpscaler(mode);
}

JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualLiveConfig(JNIEnv* env, jclass, jstring path) {
    rgt::engine::setLiveConfigPath(text(env, path));
}

JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualMotionBlur(JNIEnv*, jclass, jboolean value) {
    rgt::engine::setMotionBlur(value);
}

JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualMotionBlurSettings(JNIEnv*, jclass, jfloat strength, jfloat exposure, jint scale, jint timeout, jint memory, jboolean debug, jboolean log) {
    rgt::engine::setMotionBlurSettings(strength, exposure, scale, timeout, memory, debug, log);
}

JNIEXPORT void JNICALL
Java_top_niunaijun_blackbox_core_NativeCore_setVirtualGpuConfig(JNIEnv* env, jclass, jobjectArray keys, jobjectArray values) {
    if (!keys || !values) return;
    const jsize count = env->GetArrayLength(keys);
    if (count != env->GetArrayLength(values)) return;
    std::vector<std::pair<std::string, std::string>> options;
    for (jsize i = 0; i < count; ++i) {
        auto key = static_cast<jstring>(env->GetObjectArrayElement(keys, i));
        auto value = static_cast<jstring>(env->GetObjectArrayElement(values, i));
        if (key && value) options.emplace_back(text(env, key), text(env, value));
        if (key) env->DeleteLocalRef(key);
        if (value) env->DeleteLocalRef(value);
        if (env->ExceptionCheck()) return;
    }
    rgt::engine::setGpuConfig(options);
}
}  // extern "C"
