#define VIRTUAL_HOOK_GATE_IMPL
#include "HookGate.h"
#include "Dobby/dobby.h"

#include <android/log.h>
#include <atomic>

namespace {
std::atomic<bool> nativeOff{false};
std::atomic<bool> javaOff{false};
std::atomic<int> skipped{0};
}

void setVirtualHookGates(bool nativeHooksOff, bool javaHooksOff) {
    nativeOff.store(nativeHooksOff);
    javaOff.store(javaHooksOff);
    __android_log_print(ANDROID_LOG_WARN, "HookGate", "Native hooks %s, Java hooks %s",
                        nativeHooksOff ? "OFF from Settings" : "on", javaHooksOff ? "OFF from Settings" : "on");
}

bool virtualNativeHooksDisabled() { return nativeOff.load(); }

bool virtualJavaHooksDisabled() { return javaOff.load(); }

extern "C" int VirtualGatedDobbyHook(void* address, void* replace, void** origin) {
    if (!nativeOff.load()) return DobbyHook(address, replace, origin);
    // Nothing is patched. The original is the function itself, so a caller
    // that calls it directly still reaches the real code.
    if (origin) *origin = address;
    const int count = skipped.fetch_add(1) + 1;
    __android_log_print(ANDROID_LOG_INFO, "HookGate", "skipped hook #%d at %p (native hooks off)", count, address);
    return RT_FAILED;
}
