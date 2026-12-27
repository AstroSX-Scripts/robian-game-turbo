#pragma once
#include <jni.h>
#include <string>
namespace zygisk {
struct Api;
}
namespace game_module::screen {
// Loads the shared Java layer, which answers the menu's requests for a picture of the game in
// |dataDir|, and installs the hooks the profile needs. touches: map Java touches and give them
// low latency (JavaTouches).
bool installJavaHooks(JNIEnv* env, const std::string& dataDir, bool touches);
}  // namespace game_module::screen
