#define VIRTUAL_HOOK_GATE_IMPL
#include "HookGate.h"
#include "Dobby/dobby.h"

#include <android/log.h>
#include <atomic>

namespace {
std::atomic<bool> disabledFlag{false};
std::atomic<int> skipped{0};
}

void setVirtualHooksDisabled(bool disabled) {
    disabledFlag.store(disabled);
    __android_log_print(ANDROID_LOG_WARN, "HookGate", "All native hooks %s", disabled ? "DISABLED from Settings" : "enabled");
}

bool virtualHooksDisabled() {
    return disabledFlag.load();
}

extern "C" int VirtualGatedDobbyHook(void* address, void* replace, void** origin) {
    if (!disabledFlag.load()) return DobbyHook(address, replace, origin);
    // Nothing is patched. The original is the function itself, so a caller
    // that calls it directly still reaches the real code.
    if (origin) *origin = address;
    const int count = skipped.fetch_add(1) + 1;
    __android_log_print(ANDROID_LOG_INFO, "HookGate", "skipped hook #%d at %p (all hooks disabled)", count, address);
    return RT_FAILED;
}
