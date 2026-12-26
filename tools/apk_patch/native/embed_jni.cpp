// JNI bridge from the menu and provider added to a patched game to the engine.
#include <android/log.h>
#include <jni.h>
#include <string>
#include "engine/engine.h"

namespace engine = robian::engine;

extern "C" {
JNIEXPORT jboolean JNICALL Java_robian_embed_Engine_start(JNIEnv* env, jclass, jstring path, jint width, jint height,
                                                          jfloat refreshRate) {
    if (!engine::loadGraphicsLibraries()) {
        __android_log_print(ANDROID_LOG_ERROR, "RobianGameTurbo", "EGL and GLES are not available; nothing is hooked");
        return JNI_FALSE;
    }
    const char* chars = env->GetStringUTFChars(path, nullptr);
    if (!chars) return JNI_FALSE;
    const std::string file = chars;
    env->ReleaseStringUTFChars(path, chars);
    engine::Host host;
    host.displayWidth = width;
    host.displayHeight = height;
    host.displayMaxRefreshRate = refreshRate;
    // A game's Java launcher was drawn at full size into the reduced buffer: one corner of it filled the screen.
    host.scalesAndroidUi = false;
    engine::startFromFile(file, host);  // and follows the menu's changes
    __android_log_print(ANDROID_LOG_INFO, "RobianGameTurbo", "Engine started: display %dx%d %.0f Hz", width, height,
                        refreshRate);
    return JNI_TRUE;
}

JNIEXPORT void JNICALL Java_robian_embed_Engine_touchScale(JNIEnv* env, jclass, jfloatArray out) {
    float scale[2];
    engine::touchScale(scale);
    env->SetFloatArrayRegion(out, 0, 2, scale);
}

JNIEXPORT jboolean JNICALL Java_robian_embed_Engine_lowLatency(JNIEnv*, jclass) {
    return engine::lowLatencyWanted() ? JNI_TRUE : JNI_FALSE;
}
}
