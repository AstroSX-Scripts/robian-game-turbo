#pragma once
#include <jni.h>
namespace zygisk { struct Api; }
namespace rtx::screen {
bool installJavaHooks(JNIEnv *env);
}
