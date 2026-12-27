// Starts the engine in the program that loaded it, and says which functions it hooked
#include "../../../engine/engine.h"
#include "../../../engine/hook.h"
#include <jni.h>
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

extern "C" {
__attribute__((visibility("default"))) int injectionStart(const char* settings) {
    namespace engine = robian::engine;
    std::string profile = settings;
    std::replace(profile.begin(), profile.end(), ',', '\n');
    profile += "\n";
    if (!engine::loadGraphicsLibraries()) return 0;
    engine::Host host;
    host.displayWidth = 1280;
    host.displayHeight = 720;
    host.displayMaxRefreshRate = 120;
    engine::start(profile, host);
    return 1;
}
// Fills |out| with up to |room| addresses; returns how many there are.
__attribute__((visibility("default"))) int injectionHooked(uintptr_t* out, int room) {
    auto& registry = robian::engine::hookRegistry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    int count = 0;
    for (const auto& [target, owner] : registry.owners) {
        if (count < room) out[count] = reinterpret_cast<uintptr_t>(target) & ~uintptr_t(sizeof(void*) == 4);
        ++count;
    }
    return count;
}
JNIEXPORT jboolean JNICALL Java_InjectionTest_start(JNIEnv* env, jclass, jstring settings) {
    const char* text = env->GetStringUTFChars(settings, nullptr);
    const int started = injectionStart(text);
    env->ReleaseStringUTFChars(settings, text);
    return started != 0;
}
JNIEXPORT jlongArray JNICALL Java_InjectionTest_hooked(JNIEnv* env, jclass) {
    std::vector<uintptr_t> found(injectionHooked(nullptr, 0));
    injectionHooked(found.data(), int(found.size()));
    const std::vector<jlong> all(found.begin(), found.end());
    jlongArray out = env->NewLongArray(jsize(all.size()));
    env->SetLongArrayRegion(out, 0, jsize(all.size()), all.data());
    return out;
}
}
