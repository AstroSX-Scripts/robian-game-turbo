#pragma once
#include <jni.h>

namespace game_module::overrides {
int installJavaHooks(JNIEnv* env, jobject loader, jmethodID load, const JNINativeMethod* bridge);
}  // namespace game_module::overrides
