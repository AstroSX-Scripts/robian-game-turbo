// Reaches games that open their own copy of Android's Vulkan loader
#include "private_vulkan.h"
#include "hook.h"
#include "screen.h"
#include <android/log.h>
#include <dlfcn.h>
#include <atomic>

#if defined(__aarch64__)
// A game with its own GPU driver (Turnip, through adrenotools) loads a second
// copy of libvulkan.so, which the hooks on the system's do not touch. Every such
// loader asks dlsym for its entry points. The engine's originals are the
// system's exports and still fit: an export goes through the table of the handle
// it is given. Only lookups without a handle must stay in the copy, or the game
// would get the system's driver.
namespace {
constexpr int kLoaders = 4;
using LoaderDlsym = void* (*)(void* handle, const char* name, const void* caller);
LoaderDlsym loaderDlsym = nullptr;
void* (*originalDlsym)(void*, const char*) = nullptr;
void* systemLibrary = nullptr;
const char* systemBase = nullptr;
std::atomic<PFN_vkGetInstanceProcAddr> instanceProcs[kLoaders + 1];
std::atomic<PFN_vkGetDeviceProcAddr> deviceProcs[kLoaders + 1];

struct RoutedLoader {
    const int before = routedVulkanLoader;
    explicit RoutedLoader(int loader) { routedVulkanLoader = loader; }
    ~RoutedLoader() { routedVulkanLoader = before; }
};

void* routed(int loader, const char* name, void* resolved);

template <int Loader>
PFN_vkVoidFunction deviceProc(VkDevice device, const char* name) {
    auto result = deviceProcs[Loader].load()(device, name);
    return reinterpret_cast<PFN_vkVoidFunction>(routed(Loader, name, reinterpret_cast<void*>(result)));
}
template <int Loader>
PFN_vkVoidFunction instanceProc(VkInstance instance, const char* name) {
    auto result = instanceProcs[Loader].load()(instance, name);
    return reinterpret_cast<PFN_vkVoidFunction>(routed(Loader, name, reinterpret_cast<void*>(result)));
}
constexpr PFN_vkGetInstanceProcAddr kInstanceProcs[] = {nullptr, instanceProc<1>, instanceProc<2>, instanceProc<3>,
                                                        instanceProc<4>};
constexpr PFN_vkGetDeviceProcAddr kDeviceProcs[] = {nullptr, deviceProc<1>, deviceProc<2>, deviceProc<3>,
                                                    deviceProc<4>};

void* routed(int loader, const char* name, void* resolved) {
    if (!name || !resolved) return resolved;
    if (std::strcmp(name, "vkGetInstanceProcAddr") == 0) return reinterpret_cast<void*>(kInstanceProcs[loader]);
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0) {
        PFN_vkGetDeviceProcAddr none = nullptr;
        deviceProcs[loader].compare_exchange_strong(none, reinterpret_cast<PFN_vkGetDeviceProcAddr>(resolved));
        return reinterpret_cast<void*>(kDeviceProcs[loader]);
    }
    if (std::strcmp(name, "vkCreateInstance") == 0 || std::strncmp(name, "vkEnumerateInstance", 19) == 0)
        return resolved;
    RoutedLoader scope(loader);
    return virtualVulkanProc(name, resolved);
}

// The number of the copy |symbol| is in; 0 when it is not in a copy of the
// system's loader. Layers and other Vulkan libraries end up in a loader's
// functions themselves, so those are left alone.
int privateLoader(const char* name, void* symbol) {
    Dl_info info{};
    if (!dladdr(symbol, &info) || !info.dli_fbase || info.dli_fbase == systemBase) return 0;
    const auto* base = static_cast<const char*>(info.dli_fbase);
    const auto* system = static_cast<const char*>(originalDlsym(systemLibrary, name));
    if (!system || system - systemBase != static_cast<const char*>(symbol) - base) return 0;
    const auto own = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        const_cast<char*>(base) +
        (static_cast<const char*>(originalDlsym(systemLibrary, "vkGetInstanceProcAddr")) - systemBase));
    for (int i = 1; i <= kLoaders; ++i) {
        PFN_vkGetInstanceProcAddr known = nullptr;
        if (instanceProcs[i].compare_exchange_strong(known, own)) {
            __android_log_print(ANDROID_LOG_INFO, "VirtualRender",
                                "The game opened its own Vulkan loader (%s); hooked as %d",
                                info.dli_fname ? info.dli_fname : "?", i);
            return i;
        }
        if (known == own) return i;
    }
    static std::atomic_flag told = ATOMIC_FLAG_INIT;
    if (!told.test_and_set())
        __android_log_print(ANDROID_LOG_WARN, "VirtualRender",
                            "More than %d private Vulkan loaders; the rest are not hooked", kLoaders);
    return 0;
}

void* hookedDlsym(void* handle, const char* name) {
    // The linker picks the namespace and RTLD_NEXT's start by the caller.
    void* symbol = loaderDlsym(handle, name, __builtin_return_address(0));
    if (!symbol || !name || name[0] != 'v' || name[1] != 'k') return symbol;
    const int loader = privateLoader(name, symbol);
    return loader ? routed(loader, name, symbol) : symbol;
}
}  // namespace

void installPrivateVulkan() {
    systemLibrary = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    void* proc = systemLibrary ? dlsym(systemLibrary, "vkGetInstanceProcAddr") : nullptr;
    loaderDlsym = reinterpret_cast<LoaderDlsym>(dlsym(RTLD_DEFAULT, "__loader_dlsym"));
    void* library = dlopen("libdl.so", RTLD_NOW | RTLD_LOCAL);
    void* target = library ? dlsym(library, "dlsym") : nullptr;
    Dl_info info{};
    if (!proc || !loaderDlsym || !target || !dladdr(proc, &info) || !info.dli_fbase) {
        __android_log_print(ANDROID_LOG_WARN, "VirtualRender",
                            "Private Vulkan loaders are not hooked: vulkan=%p loader=%p dlsym=%p", proc,
                            reinterpret_cast<void*>(loaderDlsym), target);
        return;
    }
    systemBase = static_cast<const char*>(info.dli_fbase);
    const int result = robian::engine::hookFunction(target, reinterpret_cast<void*>(hookedDlsym),
                                                    reinterpret_cast<void**>(&originalDlsym));
    __android_log_print(result ? ANDROID_LOG_WARN : ANDROID_LOG_INFO, "VirtualRender", "Hook dlsym target=%p result=%d",
                        target, result);
}
#else
// Private drivers (Turnip) are 64-bit only.
void installPrivateVulkan() {}
#endif
