#pragma once
#include <jni.h>
namespace zygisk {
struct Api;
}
namespace game_module::screen {
// touches: map Java touches and give them low latency (JavaTouches).
bool installJavaHooks(JNIEnv* env, bool touches);
}  // namespace game_module::screen
