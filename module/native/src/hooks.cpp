#include "hooks.h"
#include "log.h"
#include <EGL/egl.h>
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <dobby.h>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace rtx {
namespace hook_detail {
std::vector<HookSpec> specs;
std::map<std::string, void *> libraries;
struct Installed { void *replacement; void *backup; };
std::map<void *, Installed> installed;
std::set<void *> blocked;
std::mutex routingMutex;
Original<decltype(&eglGetProcAddress)> originalEglProc;
Original<PFN_vkGetInstanceProcAddr> originalInstanceProc;
Original<PFN_vkGetDeviceProcAddr> originalDeviceProc;
__eglMustCastToProperFunctionPointerType eglProc(const char *name) {
    auto original = originalEglProc.get();
    auto real = original ? original(name) : nullptr;
    return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(routeProc(name, reinterpret_cast<void *>(real)));
}
PFN_vkVoidFunction instanceProc(VkInstance instance, const char *name) {
    auto original = originalInstanceProc.get();
    auto real = original ? original(instance, name) : nullptr;
    return reinterpret_cast<PFN_vkVoidFunction>(routeProc(name, reinterpret_cast<void *>(real)));
}
PFN_vkVoidFunction deviceProc(VkDevice device, const char *name) {
    auto original = originalDeviceProc.get();
    auto real = original ? original(device, name) : nullptr;
    return reinterpret_cast<PFN_vkVoidFunction>(routeProc(name, reinterpret_cast<void *>(real)));
}
}
void addHook(HookSpec spec) {
    for (const auto &existing : hook_detail::specs) {
        if (!strcmp(existing.library, spec.library) && !strcmp(existing.symbol, spec.symbol)) {
            RTX_WARN("[Hook] duplicate registration skipped: %s!%s", spec.library, spec.symbol);
            return;
        }
    }
    hook_detail::specs.push_back(spec);
}
void initializeDobby() {
#if defined(__aarch64__)
    dobby_enable_near_branch_trampoline();
    RTX_INFO("[Install] ARM64 hooks require a four-byte entry branch; wide fallbacks rejected");
#endif
}
void *findSymbol(const char *library, const char *symbol) {
    auto [entry, fresh] = hook_detail::libraries.emplace(library, nullptr);
    if (fresh) entry->second = dlopen(library, RTLD_NOW | RTLD_LOCAL);
    return entry->second ? dlsym(entry->second, symbol) : nullptr;
}
void *findOriginalSymbol(const char *library, const char *symbol) {
    void *address = findSymbol(library, symbol);
    auto found = hook_detail::installed.find(address);
    return found == hook_detail::installed.end() ? address : found->second.backup;
}
void *routeProc(const char *symbol, void *real) {
    if (!symbol || !real) return real;
    std::lock_guard<std::mutex> lock(hook_detail::routingMutex);
    if (hook_detail::blocked.count(real)) return real;
    for (const auto &spec : hook_detail::specs) {
        if (strcmp(spec.symbol, symbol)) continue;
        if (real == spec.replacement) return real;
        if (!spec.load(spec.slot)) spec.save(spec.slot, real);
        return spec.replacement;
    }
    return real;
}
size_t installHooks() {
    using namespace hook_detail;
    // Install one shared router per API; features never hook each other's routers.
    addHook(hook("libEGL.so", "eglGetProcAddress", eglProc, originalEglProc));
    addHook(hook("libvulkan.so", "vkGetInstanceProcAddr", instanceProc, originalInstanceProc));
    addHook(hook("libvulkan.so", "vkGetDeviceProcAddr", deviceProc, originalDeviceProc));
    // Detect unrelated API names aliased to one stub before patching any of
    // them. One replacement cannot safely implement different entry contracts.
    std::vector<void *> addresses;
    std::map<void *, std::string> names;
    for (const auto &spec : specs) {
        void *address = findSymbol(spec.library, spec.symbol);
        addresses.push_back(address);
        if (!address) continue;
        std::string canonical = !strcmp(spec.symbol, "vkGetPhysicalDeviceProperties2KHR")
            ? "vkGetPhysicalDeviceProperties2" : spec.symbol;
        if (canonical == "eglSwapBuffersWithDamageEXT") canonical = "eglSwapBuffersWithDamageKHR";
        auto [item, fresh] = names.emplace(address, canonical);
        if (!fresh && item->second != canonical) blocked.insert(address);
    }
    size_t count = 0;
    for (size_t index = 0; index < specs.size(); ++index) {
        const auto &spec = specs[index];
        void *address = addresses[index];
        if (!address) { RTX_WARN("[Hook] unavailable %s!%s", spec.library, spec.symbol); continue; }
        if (blocked.count(address)) { RTX_WARN("[Hook] unsafe shared stub skipped: %s", spec.symbol); continue; }
        auto existing = installed.find(address);
        if (existing != installed.end()) {
            // Aliased Vulkan core/KHR exports must share the first trampoline.
            spec.save(spec.slot, existing->second.backup);
            ++count;
            continue;
        }
        dobby_dummy_func_t backup = nullptr;
        int result = DobbyHook(address, reinterpret_cast<dobby_dummy_func_t>(spec.replacement), &backup);
        if (result || !backup) { RTX_WARN("[Hook] FAILED %s!%s rc=%d", spec.library, spec.symbol, result); continue; }
        spec.save(spec.slot, reinterpret_cast<void *>(backup));
        installed.emplace(address, Installed{spec.replacement, reinterpret_cast<void *>(backup)});
        ++count;
        RTX_INFO("[Hook] OK %s!%s target=%p replacement=%p original=%p",
                 spec.library, spec.symbol, address, spec.replacement, reinterpret_cast<void *>(backup));
    }
    RTX_INFO("[Install] Hook setup finished: %zu/%zu exports active", count, specs.size());
    return count;
}
}
