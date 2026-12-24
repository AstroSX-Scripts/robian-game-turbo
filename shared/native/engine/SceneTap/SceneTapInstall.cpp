// Hooks SceneTap's Vulkan functions on libvulkan's exports. Engine builds only
// (needs Dobby through Hook.h).
#include "SceneTapVulkan.h"
#include "SceneTap.h"
#include "../Hook.h"
#include <dlfcn.h>
#include <mutex>

namespace rgt::scene_tap {
void installVulkan(void* (*chain)(const char* name, void* original)) {
    if (!enabled()) return;
    static std::once_flag once;
    std::call_once(once, [&] {
        void* library = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        for (int i = 0; library && i < hookCount(); ++i) {
            void* target = dlsym(library, hookName(i));
            // Another hook's: it calls behind() for these.
            if (!target || hookOriginal(i) || engine::isHooked(target)) continue;
            void* original = nullptr;
            if (engine::hookFunction(target, hookWrapper(i), &original, "scene_tap") != 0 || !original) {
                __android_log_print(ANDROID_LOG_WARN, "SceneTap", "Hook %s failed", hookName(i));
                continue;
            }
            setHook(i, target, chain ? chain(hookName(i), original) : original);
        }
    });
}
}  // namespace rgt::scene_tap
