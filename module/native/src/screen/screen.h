#pragma once
#include <jni.h>
namespace zygisk {
struct Api;
}
namespace game_module::screen {
bool installJavaHooks(JNIEnv* env);
}
