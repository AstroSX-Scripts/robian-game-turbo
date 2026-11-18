#pragma once
#include <jni.h>

namespace rtx::overrides {
int installJavaHooks(JNIEnv *env, jobject loader, jmethodID load, const JNINativeMethod *bridge);
}
