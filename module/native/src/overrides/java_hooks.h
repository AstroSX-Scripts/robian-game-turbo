#pragma once
#include <jni.h>

namespace game_module::overrides {
// Writes the overridden values into android.os.Build's static fields. Plain JNI:
// works even when LSPlant (needed for the SystemProperties hooks) cannot start.
int applyBuildFields(JNIEnv* env);
int installJavaHooks(JNIEnv* env, jobject loader, jmethodID load, const JNINativeMethod* bridge);
}  // namespace game_module::overrides
