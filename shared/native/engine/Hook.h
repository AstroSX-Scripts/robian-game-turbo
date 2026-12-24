#pragma once
#include "../rgt_target.h"
#include <android/log.h>
#include <dobby.h>
#include <cstring>
#include <map>
#include <mutex>

namespace rgt::engine {
// Every address hooked through hookFunction, with who hooked it. Dobby refuses
// a second hook on an address, so RenderTap (which wraps everything) skips the
// engine's functions, and a late engine hook on a function RenderTap took says
// so in the log instead of failing quietly.
struct HookRegistry {
    std::mutex mutex;
    std::map<void*, const char*> owners;
};
inline HookRegistry& hookRegistry() {
    static HookRegistry registry;
    return registry;
}
inline bool isHooked(void* target) {
    HookRegistry& registry = hookRegistry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    return registry.owners.count(target) != 0;
}

// Inline-hooks |target|, storing the trampoline to the original in |*original|.
// Returns 0 on success. Hides the one place where the two Dobby builds differ.
inline int hookFunction(void* target, void* replacement, void** original, const char* owner = "engine") {
    {
        HookRegistry& registry = hookRegistry();
        std::lock_guard<std::mutex> lock(registry.mutex);
        auto found = registry.owners.find(target);
        if (found != registry.owners.end()) {
            __android_log_print(ANDROID_LOG_WARN, "VirtualRender", "%s cannot hook %p: %s hooked it first%s", owner, target,
                                found->second,
                                std::strcmp(found->second, "render_tap") == 0 ? " (turn RenderTap off for this feature)" : "");
            return -1;
        }
    }
#if RGT_DOBBY_TYPED_HOOK
    const int result = DobbyHook(target, reinterpret_cast<dobby_dummy_func_t>(replacement),
                                 reinterpret_cast<dobby_dummy_func_t*>(original));
#else
    const int result = DobbyHook(target, replacement, original);
#endif
    if (result == 0) {
        HookRegistry& registry = hookRegistry();
        std::lock_guard<std::mutex> lock(registry.mutex);
        registry.owners[target] = owner;
    }
    return result;
}
}  // namespace rgt::engine
