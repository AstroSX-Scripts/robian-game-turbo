```cpp
// ============================================================================
// RTX GPU Spoofer — Native Zygisk Next API v4 Module (NO Dobby / Pure ZN API)
// Target Package : com.yassernull.test
// Target GPU Name: "rtx"
// Header Used    : zygisk_next_api.h (ZYGISK_NEXT_API_VERSION = 4)
//
// How This Module Uses ZygiskNextAPI (zygisk_next_api.h):
// 1. Symbol Resolution (`api->newSymbolResolver`, `api->symbolLookup`,
//    `api->forEachSymbols`, `api->getBaseAddress`, `api->freeSymbolResolver`):
//    - Resolves symbols (including `.gnu_debugdata` internal symbols) across
//      libGLESv1_CM.so, libGLESv2.so, libGLESv3.so, libEGL.so, libvulkan.so,
//      libdl.so, libc.so, libselinux.so, and vendor GPU drivers.
// 2. Global Inline Hooking (`api->inlineHook`):
//    - Uses Zygisk Next's built-in `inlineHook` directly (no Dobby needed)
//      to hook exported and internal functions globally across the process.
// 3. Per-Library PLT Hooking (`api->pltHook`):
//    - Scans all loaded ELF images via `dl_iterate_phdr` and `getBaseAddress`,
//      applying `api->pltHook(base_addr, symbol, ...)` to every loaded `.so`.
//    - Also intercepts `dlopen` / `android_dlopen_ext` so any library loaded
//      later at runtime is immediately hooked via `api->pltHook` on the fly.
// 4. Multi-Path Target Process Detection (`com.yassernull.test`):
//    - Path A: Direct `/proc/self/cmdline` check if injected directly.
//    - Path B: HyperOS Rust Runtime callback via `api->getRuntime()` and
//              `ZygiskNextHyosModule` (`onAppSpecialized`).
//    - Path C: Inline hook on `selinux_android_setcontext` (in `libselinux.so`)
//              and `prctl(PR_SET_NAME)` to catch app specialization dynamically.
// 5. Ultra-Deep Diagnostic Logging (`logcat -s RTX_SPOOF_ZN:V`):
//    - Logs every API call, resolver result, base address, symbol size,
//      hook status (ZN_SUCCESS vs ZN_FAILED), caller library + offset, and
//      original vs. spoofed GPU values.
// ============================================================================

#include "zygisk_next_api.h"

#include <android/dlext.h>
#include <android/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <inttypes.h>
#include <link.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/system_properties.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <set>
#include <string>
#include <vector>

// ============================================================================
// Configuration & Deep Logging Macros
// ============================================================================

#define LOG_TAG "RTX_SPOOF_ZN"

#define TARGET_PACKAGE "com.yassernull.test"
#define SPOOF_GPU_NAME "rtx"
#define SPOOF_GPU_VENDOR "NVIDIA Corporation"
#define SPOOF_GL_VERSION "OpenGL ES 3.2 NVIDIA rtx"
#define SPOOF_GLSL_VERSION "OpenGL ES GLSL ES 3.20 NVIDIA rtx"
#define SPOOF_VK_DRIVER_INFO "NVIDIA rtx Proprietary Android Driver"
#define SPOOF_NVIDIA_VENDOR_ID 0x10DE
#define SPOOF_NVIDIA_DEVICE_ID 0x2684

#define LOGD(fmt, ...)                                                         \
    __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG,                            \
                        "[PID:%d|TID:%d][DBG] " fmt, getpid(), gettid(),       \
                        ##__VA_ARGS__)
#define LOGI(fmt, ...)                                                         \
    __android_log_print(ANDROID_LOG_INFO, LOG_TAG,                             \
                        "[PID:%d|TID:%d][INF] " fmt, getpid(), gettid(),       \
                        ##__VA_ARGS__)
#define LOGW(fmt, ...)                                                         \
    __android_log_print(ANDROID_LOG_WARN, LOG_TAG,                             \
                        "[PID:%d|TID:%d][WRN] " fmt, getpid(), gettid(),       \
                        ##__VA_ARGS__)
#define LOGE(fmt, ...)                                                         \
    __android_log_print(ANDROID_LOG_ERROR, LOG_TAG,                            \
                        "[PID:%d|TID:%d][ERR] " fmt, getpid(), gettid(),       \
                        ##__VA_ARGS__)

// ============================================================================
// Global State (Saved from onModuleLoaded)
// ============================================================================

static void *g_self_handle = nullptr;
static const struct ZygiskNextAPI *g_api = nullptr;
static std::atomic<bool> g_hooks_installed{false};
static std::mutex g_hook_mutex;
static std::set<void *> g_plt_hooked_bases;

// ============================================================================
// Graphics Types & Constants (OpenGL ES, EGL, Vulkan)
// ============================================================================

// OpenGL ES
typedef unsigned int GLenum;
typedef unsigned char GLubyte;
typedef unsigned int GLuint;
typedef int GLint;

#define GL_VENDOR 0x1F00
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_EXTENSIONS 0x1F03
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C

// EGL
typedef void *EGLDisplay;
typedef int32_t EGLint;
typedef void (*__eglMustCastToProperFunctionPointerType)(void);

#define EGL_VENDOR 0x3053
#define EGL_VERSION 0x3054
#define EGL_EXTENSIONS 0x3055
#define EGL_CLIENT_APIS 0x308D

// Vulkan
typedef void *VkInstance;
typedef void *VkPhysicalDevice;
typedef void *VkDevice;
typedef void (*PFN_vkVoidFunction)(void);

#define VK_MAX_PHYSICAL_DEVICE_NAME_SIZE 256U
#define VK_UUID_SIZE 16U
#define VK_MAX_DRIVER_NAME_SIZE 256U
#define VK_MAX_DRIVER_INFO_SIZE 256U

typedef enum VkStructureType {
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 = 1000059001,
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES = 1000071004,
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES = 1000196000,
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES = 49,
    VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES = 50,
    VK_STRUCTURE_TYPE_MAX_ENUM = 0x7FFFFFFF
} VkStructureType;

typedef enum VkPhysicalDeviceType {
    VK_PHYSICAL_DEVICE_TYPE_OTHER = 0,
    VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU = 1,
    VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU = 2,
    VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU = 3,
    VK_PHYSICAL_DEVICE_TYPE_CPU = 4,
    VK_PHYSICAL_DEVICE_TYPE_MAX_ENUM = 0x7FFFFFFF
} VkPhysicalDeviceType;

struct VkPhysicalDevicePropertiesPrefix {
    uint32_t apiVersion;
    uint32_t driverVersion;
    uint32_t vendorID;
    uint32_t deviceID;
    VkPhysicalDeviceType deviceType;
    char deviceName[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
    uint8_t pipelineCacheUUID[VK_UUID_SIZE];
};

struct VkBaseOutStructure {
    VkStructureType sType;
    struct VkBaseOutStructure *pNext;
};

struct VkPhysicalDeviceProperties2Prefix {
    VkStructureType sType;
    void *pNext;
    VkPhysicalDevicePropertiesPrefix properties;
};

struct VkConformanceVersion {
    uint8_t major;
    uint8_t minor;
    uint8_t subminor;
    uint8_t patch;
};

struct VkPhysicalDeviceDriverPropertiesPrefix {
    VkStructureType sType;
    void *pNext;
    uint32_t driverID;
    char driverName[VK_MAX_DRIVER_NAME_SIZE];
    char driverInfo[VK_MAX_DRIVER_INFO_SIZE];
    VkConformanceVersion conformanceVersion;
};

// ============================================================================
// Original Function Pointer Storage
// ============================================================================

// OpenGL ES (GLESv1_CM, GLESv2, GLESv3)
typedef const GLubyte *(*pfn_glGetString)(GLenum name);
typedef const GLubyte *(*pfn_glGetStringi)(GLenum name, GLuint index);
static pfn_glGetString orig_glGetString = nullptr;
static pfn_glGetStringi orig_glGetStringi = nullptr;

// Separate backups in case GLESv1_CM and GLESv2 have distinct function bodies
static pfn_glGetString orig_glGetString_v1 = nullptr;

// EGL
typedef const char *(*pfn_eglQueryString)(EGLDisplay dpy, EGLint name);
typedef __eglMustCastToProperFunctionPointerType (*pfn_eglGetProcAddress)(
    const char *procname);
static pfn_eglQueryString orig_eglQueryString = nullptr;
static pfn_eglGetProcAddress orig_eglGetProcAddress = nullptr;

// Vulkan
typedef void (*pfn_vkGetPhysicalDeviceProperties)(
    VkPhysicalDevice physicalDevice, void *pProperties);
typedef void (*pfn_vkGetPhysicalDeviceProperties2)(
    VkPhysicalDevice physicalDevice, void *pProperties);
typedef void (*pfn_vkGetPhysicalDeviceProperties2KHR)(
    VkPhysicalDevice physicalDevice, void *pProperties);
typedef PFN_vkVoidFunction (*pfn_vkGetInstanceProcAddr)(VkInstance instance,
                                                        const char *pName);
typedef PFN_vkVoidFunction (*pfn_vkGetDeviceProcAddr)(VkDevice device,
                                                      const char *pName);

static pfn_vkGetPhysicalDeviceProperties orig_vkGetPhysicalDeviceProperties =
    nullptr;
static pfn_vkGetPhysicalDeviceProperties2 orig_vkGetPhysicalDeviceProperties2 =
    nullptr;
static pfn_vkGetPhysicalDeviceProperties2KHR
    orig_vkGetPhysicalDeviceProperties2KHR = nullptr;
static pfn_vkGetInstanceProcAddr orig_vkGetInstanceProcAddr = nullptr;
static pfn_vkGetDeviceProcAddr orig_vkGetDeviceProcAddr = nullptr;

// Dynamic Linker (libdl.so)
typedef void *(*pfn_dlopen)(const char *filename, int flag);
typedef void *(*pfn_android_dlopen_ext)(const char *filename, int flags,
                                        const android_dlextinfo *extinfo);
typedef void *(*pfn_dlsym)(void *handle, const char *symbol);

static pfn_dlopen orig_dlopen = nullptr;
static pfn_android_dlopen_ext orig_android_dlopen_ext = nullptr;
static pfn_dlsym orig_dlsym = nullptr;

// System Properties (libc.so)
typedef int (*pfn_system_property_get)(const char *name, char *value);
typedef void (*prop_read_cb_t)(void *cookie, const char *name,
                               const char *value, uint32_t serial);
typedef void (*pfn_system_property_read_callback)(const prop_info *pi,
                                                  prop_read_cb_t callback,
                                                  void *cookie);

static pfn_system_property_get orig_system_property_get = nullptr;
static pfn_system_property_read_callback orig_system_property_read_callback =
    nullptr;

// Process Specialization Catcher (libselinux.so)
typedef int (*pfn_selinux_android_setcontext)(uid_t uid, bool isSystemServer,
                                              const char *seinfo,
                                              const char *pkgname);
static pfn_selinux_android_setcontext orig_selinux_android_setcontext = nullptr;

// Forward declaration
static void installAllGpuHooks(const char *triggerSource);
static void applyPltHooksToLibrary(const char *libLabel, void *baseAddr);

// ============================================================================
// Helper Utilities: Caller Tracing & Process Name Check
// ============================================================================

static std::string getCallerDetails(const void *retAddr) {
    Dl_info info{};
    if (retAddr && dladdr(retAddr, &info) && info.dli_fname) {
        uintptr_t offset =
            reinterpret_cast<uintptr_t>(retAddr) -
            reinterpret_cast<uintptr_t>(info.dli_fbase);
        char buf[512];
        snprintf(buf, sizeof(buf), "%s+0x%" PRIxPTR " (%s)", info.dli_fname,
                 offset, info.dli_sname ? info.dli_sname : "unknown_sym");
        return std::string(buf);
    }
    return "unknown_caller";
}

static std::string readCurrentProcessName() {
    char buf[256] = {0};
    int fd = open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n > 0) {
            buf[n] = '\0';
            return std::string(buf);
        }
    }
    return "";
}

static bool isTargetProcessName(const char *name) {
    if (!name || name[0] == '\0') return false;
    size_t targetLen = strlen(TARGET_PACKAGE);
    if (strcmp(name, TARGET_PACKAGE) == 0) return true;
    // Also match sub-processes like com.yassernull.test:render or com.yassernull.test:gpu
    if (strncmp(name, TARGET_PACKAGE, targetLen) == 0 &&
        name[targetLen] == ':') {
        return true;
    }
    return false;
}

// ============================================================================
// 1. OpenGL ES Hook Handlers
// ============================================================================

static const char *glEnumToStr(GLenum name) {
    switch (name) {
        case GL_VENDOR:
            return "GL_VENDOR(0x1F00)";
        case GL_RENDERER:
            return "GL_RENDERER(0x1F01)";
        case GL_VERSION:
            return "GL_VERSION(0x1F02)";
        case GL_EXTENSIONS:
            return "GL_EXTENSIONS(0x1F03)";
        case GL_SHADING_LANGUAGE_VERSION:
            return "GL_SHADING_LANGUAGE_VERSION(0x8B8C)";
        default:
            return "GL_UNKNOWN_ENUM";
    }
}

static const GLubyte *hook_glGetString(GLenum name) {
    const void *caller = __builtin_return_address(0);
    std::string callerStr = getCallerDetails(caller);

    const GLubyte *origVal = nullptr;
    if (orig_glGetString) {
        origVal = orig_glGetString(name);
    } else if (orig_glGetString_v1) {
        origVal = orig_glGetString_v1(name);
    }
    const char *origCStr =
        origVal ? reinterpret_cast<const char *>(origVal) : "NULL";

    if (name == GL_RENDERER) {
        LOGI("[OpenGL] glGetString(GL_RENDERER) INTERCEPTED! Caller: %s | "
             "Original: '%s' ==> Spoofed: '%s'",
             callerStr.c_str(), origCStr, SPOOF_GPU_NAME);
        return reinterpret_cast<const GLubyte *>(SPOOF_GPU_NAME);
    }

    if (name == GL_VENDOR) {
        LOGI("[OpenGL] glGetString(GL_VENDOR) INTERCEPTED! Caller: %s | "
             "Original: '%s' ==> Spoofed: '%s'",
             callerStr.c_str(), origCStr, SPOOF_GPU_VENDOR);
        return reinterpret_cast<const GLubyte *>(SPOOF_GPU_VENDOR);
    }

    if (name == GL_VERSION) {
        LOGI("[OpenGL] glGetString(GL_VERSION) INTERCEPTED! Caller: %s | "
             "Original: '%s' ==> Spoofed: '%s'",
             callerStr.c_str(), origCStr, SPOOF_GL_VERSION);
        return reinterpret_cast<const GLubyte *>(SPOOF_GL_VERSION);
    }

    if (name == GL_SHADING_LANGUAGE_VERSION) {
        LOGI("[OpenGL] glGetString(GL_SHADING_LANGUAGE_VERSION) INTERCEPTED! "
             "Caller: %s | Original: '%s' ==> Spoofed: '%s'",
             callerStr.c_str(), origCStr, SPOOF_GLSL_VERSION);
        return reinterpret_cast<const GLubyte *>(SPOOF_GLSL_VERSION);
    }

    LOGD("[OpenGL] glGetString(%s [0x%X]) passthrough | Caller: %s | "
         "Value: '%.100s'",
         glEnumToStr(name), name, callerStr.c_str(), origCStr);
    return origVal;
}

static const GLubyte *hook_glGetString_v1(GLenum name) {
    // Dedicated handler in case libGLESv1_CM.so has a separate function body
    return hook_glGetString(name);
}

static const GLubyte *hook_glGetStringi(GLenum name, GLuint index) {
    const void *caller = __builtin_return_address(0);
    std::string callerStr = getCallerDetails(caller);

    const GLubyte *origVal =
        orig_glGetStringi ? orig_glGetStringi(name, index) : nullptr;
    const char *origCStr =
        origVal ? reinterpret_cast<const char *>(origVal) : "NULL";

    if (name == GL_RENDERER) {
        LOGI("[OpenGL] glGetStringi(GL_RENDERER, idx=%u) INTERCEPTED! "
             "Caller: %s | Original: '%s' ==> Spoofed: '%s'",
             index, callerStr.c_str(), origCStr, SPOOF_GPU_NAME);
        return reinterpret_cast<const GLubyte *>(SPOOF_GPU_NAME);
    }

    if (name == GL_VENDOR) {
        LOGI("[OpenGL] glGetStringi(GL_VENDOR, idx=%u) INTERCEPTED! "
             "Caller: %s | Original: '%s' ==> Spoofed: '%s'",
             index, callerStr.c_str(), origCStr, SPOOF_GPU_VENDOR);
        return reinterpret_cast<const GLubyte *>(SPOOF_GPU_VENDOR);
    }

    LOGD("[OpenGL] glGetStringi(%s [0x%X], idx=%u) passthrough | Caller: %s | "
         "Value: '%.100s'",
         glEnumToStr(name), name, index, callerStr.c_str(), origCStr);
    return origVal;
}

// ============================================================================
// 2. EGL Hook Handlers
// ============================================================================

static const char *hook_eglQueryString(EGLDisplay dpy, EGLint name) {
    const void *caller = __builtin_return_address(0);
    std::string callerStr = getCallerDetails(caller);

    const char *origStr =
        orig_eglQueryString ? orig_eglQueryString(dpy, name) : nullptr;

    if (name == EGL_VENDOR) {
        LOGI("[EGL] eglQueryString(EGL_VENDOR) INTERCEPTED! Caller: %s | "
             "Original: '%s' ==> Spoofed: '%s'",
             callerStr.c_str(), origStr ? origStr : "NULL", SPOOF_GPU_VENDOR);
        return SPOOF_GPU_VENDOR;
    }

    LOGD("[EGL] eglQueryString(dpy=%p, name=0x%X) passthrough | Caller: %s | "
         "Value: '%.100s'",
         dpy, name, callerStr.c_str(), origStr ? origStr : "NULL");
    return origStr;
}

static __eglMustCastToProperFunctionPointerType hook_eglGetProcAddress(
    const char *procname) {
    const void *caller = __builtin_return_address(0);
    std::string callerStr = getCallerDetails(caller);

    __eglMustCastToProperFunctionPointerType realFn =
        orig_eglGetProcAddress ? orig_eglGetProcAddress(procname) : nullptr;

    if (!procname) {
        LOGW("[EGL] eglGetProcAddress(NULL) called by %s", callerStr.c_str());
        return realFn;
    }

    if (strcmp(procname, "glGetString") == 0) {
        if (realFn && !orig_glGetString) {
            orig_glGetString = reinterpret_cast<pfn_glGetString>(realFn);
        }
        LOGI("[EGL] eglGetProcAddress('glGetString') INTERCEPTED! "
             "RealPtr=%p ==> Redirected to hook_glGetString | Caller: %s",
             reinterpret_cast<void *>(realFn), callerStr.c_str());
        return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(
            hook_glGetString);
    }

    if (strcmp(procname, "glGetStringi") == 0) {
        if (realFn && !orig_glGetStringi) {
            orig_glGetStringi = reinterpret_cast<pfn_glGetStringi>(realFn);
        }
        LOGI("[EGL] eglGetProcAddress('glGetStringi') INTERCEPTED! "
             "RealPtr=%p ==> Redirected to hook_glGetStringi | Caller: %s",
             reinterpret_cast<void *>(realFn), callerStr.c_str());
        return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(
            hook_glGetStringi);
    }

    if (strcmp(procname, "eglQueryString") == 0) {
        if (realFn && !orig_eglQueryString) {
            orig_eglQueryString = reinterpret_cast<pfn_eglQueryString>(realFn);
        }
        LOGI("[EGL] eglGetProcAddress('eglQueryString') INTERCEPTED! "
             "RealPtr=%p ==> Redirected to hook_eglQueryString | Caller: %s",
             reinterpret_cast<void *>(realFn), callerStr.c_str());
        return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(
            hook_eglQueryString);
    }

    LOGD("[EGL] eglGetProcAddress('%s') -> %p | Caller: %s", procname,
         reinterpret_cast<void *>(realFn), callerStr.c_str());
    return realFn;
}

// ============================================================================
// 3. Vulkan Hook Handlers
// ============================================================================

static void spoofVkPropsStruct(VkPhysicalDevicePropertiesPrefix *props,
                               const char *funcLabel,
                               const std::string &callerStr) {
    if (!props) {
        LOGW("[Vulkan] %s called with NULL properties struct! Caller: %s",
             funcLabel, callerStr.c_str());
        return;
    }

    char oldName[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
    strncpy(oldName, props->deviceName, sizeof(oldName) - 1);
    oldName[sizeof(oldName) - 1] = '\0';

    uint32_t oldVendor = props->vendorID;
    uint32_t oldDevice = props->deviceID;
    VkPhysicalDeviceType oldType = props->deviceType;

    memset(props->deviceName, 0, VK_MAX_PHYSICAL_DEVICE_NAME_SIZE);
    strncpy(props->deviceName, SPOOF_GPU_NAME,
            VK_MAX_PHYSICAL_DEVICE_NAME_SIZE - 1);

    props->vendorID = SPOOF_NVIDIA_VENDOR_ID;
    props->deviceID = SPOOF_NVIDIA_DEVICE_ID;
    props->deviceType = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;

    LOGI("[Vulkan] %s INTERCEPTED! Caller: %s\n"
         "         -> deviceName : '%s' ==> '%s'\n"
         "         -> vendorID   : 0x%04X ==> 0x%04X\n"
         "         -> deviceID   : 0x%04X ==> 0x%04X\n"
         "         -> deviceType : %d ==> %d (DISCRETE_GPU)",
         funcLabel, callerStr.c_str(), oldName, props->deviceName, oldVendor,
         props->vendorID, oldDevice, props->deviceID, (int)oldType,
         (int)props->deviceType);
}

static void spoofVkPNextChain(void *pNext, const char *funcLabel,
                              const std::string &callerStr) {
    VkBaseOutStructure *node = reinterpret_cast<VkBaseOutStructure *>(pNext);
    int depth = 0;
    while (node && depth < 32) {
        LOGD("[Vulkan] %s pNext[depth=%d] sType=%d at %p", funcLabel, depth,
             (int)node->sType, node);

        if (node->sType ==
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES) {
            auto *drv =
                reinterpret_cast<VkPhysicalDeviceDriverPropertiesPrefix *>(
                    node);
            char oldDrvName[VK_MAX_DRIVER_NAME_SIZE];
            char oldDrvInfo[VK_MAX_DRIVER_INFO_SIZE];
            strncpy(oldDrvName, drv->driverName, sizeof(oldDrvName) - 1);
            oldDrvName[sizeof(oldDrvName) - 1] = '\0';
            strncpy(oldDrvInfo, drv->driverInfo, sizeof(oldDrvInfo) - 1);
            oldDrvInfo[sizeof(oldDrvInfo) - 1] = '\0';

            memset(drv->driverName, 0, VK_MAX_DRIVER_NAME_SIZE);
            strncpy(drv->driverName, SPOOF_GPU_NAME,
                    VK_MAX_DRIVER_NAME_SIZE - 1);

            memset(drv->driverInfo, 0, VK_MAX_DRIVER_INFO_SIZE);
            strncpy(drv->driverInfo, SPOOF_VK_DRIVER_INFO,
                    VK_MAX_DRIVER_INFO_SIZE - 1);

            LOGI("[Vulkan] %s pNext(VkPhysicalDeviceDriverProperties) "
                 "INTERCEPTED! Caller: %s | driverName: '%s' ==> '%s' | "
                 "driverInfo: '%s' ==> '%s'",
                 funcLabel, callerStr.c_str(), oldDrvName, drv->driverName,
                 oldDrvInfo, drv->driverInfo);
        }

        node = node->pNext;
        depth++;
    }
}

static void hook_vkGetPhysicalDeviceProperties(
    VkPhysicalDevice physicalDevice, void *pProperties) {
    const void *caller = __builtin_return_address(0);
    std::string callerStr = getCallerDetails(caller);

    if (orig_vkGetPhysicalDeviceProperties) {
        orig_vkGetPhysicalDeviceProperties(physicalDevice, pProperties);
    } else {
        LOGE("[Vulkan] orig_vkGetPhysicalDeviceProperties is NULL! Caller: %s",
             callerStr.c_str());
        return;
    }

    spoofVkPropsStruct(
        reinterpret_cast<VkPhysicalDevicePropertiesPrefix *>(pProperties),
        "vkGetPhysicalDeviceProperties", callerStr);
}

static void hook_vkGetPhysicalDeviceProperties2(
    VkPhysicalDevice physicalDevice, void *pProperties) {
    const void *caller = __builtin_return_address(0);
    std::string callerStr = getCallerDetails(caller);

    if (orig_vkGetPhysicalDeviceProperties2) {
        orig_vkGetPhysicalDeviceProperties2(physicalDevice, pProperties);
    } else if (orig_vkGetPhysicalDeviceProperties2KHR) {
        orig_vkGetPhysicalDeviceProperties2KHR(physicalDevice, pProperties);
    } else {
        LOGE("[Vulkan] orig_vkGetPhysicalDeviceProperties2 is NULL! Caller: %s",
             callerStr.c_str());
        return;
    }

    auto *props2 =
        reinterpret_cast<VkPhysicalDeviceProperties2Prefix *>(pProperties);
    if (props2) {
        spoofVkPropsStruct(&props2->properties,
                           "vkGetPhysicalDeviceProperties2", callerStr);
        spoofVkPNextChain(props2->pNext, "vkGetPhysicalDeviceProperties2",
                          callerStr);
    }
}

static void hook_vkGetPhysicalDeviceProperties2KHR(
    VkPhysicalDevice physicalDevice, void *pProperties) {
    const void *caller = __builtin_return_address(0);
    std::string callerStr = getCallerDetails(caller);

    if (orig_vkGetPhysicalDeviceProperties2KHR) {
        orig_vkGetPhysicalDeviceProperties2KHR(physicalDevice, pProperties);
    } else if (orig_vkGetPhysicalDeviceProperties2) {
        orig_vkGetPhysicalDeviceProperties2(physicalDevice, pProperties);
    } else {
        LOGE("[Vulkan] orig_vkGetPhysicalDeviceProperties2KHR is NULL! "
             "Caller: %s",
             callerStr.c_str());
        return;
    }

    auto *props2 =
        reinterpret_cast<VkPhysicalDeviceProperties2Prefix *>(pProperties);
    if (props2) {
        spoofVkPropsStruct(&props2->properties,
                           "vkGetPhysicalDeviceProperties2KHR", callerStr);
        spoofVkPNextChain(props2->pNext, "vkGetPhysicalDeviceProperties2KHR",
                          callerStr);
    }
}

static PFN_vkVoidFunction hook_vkGetDeviceProcAddr(VkDevice device,
                                                   const char *pName) {
    const void *caller = __builtin_return_address(0);
    std::string callerStr = getCallerDetails(caller);

    PFN_vkVoidFunction realFn =
        orig_vkGetDeviceProcAddr ? orig_vkGetDeviceProcAddr(device, pName)
                                 : nullptr;
    if (!pName) return realFn;

    LOGD("[Vulkan] vkGetDeviceProcAddr(dev=%p, '%s') -> %p | Caller: %s",
         device, pName, reinterpret_cast<void *>(realFn), callerStr.c_str());
    return realFn;
}

static PFN_vkVoidFunction hook_vkGetInstanceProcAddr(VkInstance instance,
                                                     const char *pName) {
    const void *caller = __builtin_return_address(0);
    std::string callerStr = getCallerDetails(caller);

    PFN_vkVoidFunction realFn =
        orig_vkGetInstanceProcAddr
            ? orig_vkGetInstanceProcAddr(instance, pName)
            : nullptr;

    if (!pName) {
        LOGW("[Vulkan] vkGetInstanceProcAddr(inst=%p, NULL) | Caller: %s",
             instance, callerStr.c_str());
        return realFn;
    }

    if (strcmp(pName, "vkGetPhysicalDeviceProperties") == 0) {
        if (realFn && !orig_vkGetPhysicalDeviceProperties) {
            orig_vkGetPhysicalDeviceProperties =
                reinterpret_cast<pfn_vkGetPhysicalDeviceProperties>(realFn);
        }
        LOGI("[Vulkan] vkGetInstanceProcAddr('vkGetPhysicalDeviceProperties') "
             "INTERCEPTED! RealPtr=%p ==> Redirected to hook | Caller: %s",
             reinterpret_cast<void *>(realFn), callerStr.c_str());
        return reinterpret_cast<PFN_vkVoidFunction>(
            hook_vkGetPhysicalDeviceProperties);
    }

    if (strcmp(pName, "vkGetPhysicalDeviceProperties2") == 0) {
        if (realFn && !orig_vkGetPhysicalDeviceProperties2) {
            orig_vkGetPhysicalDeviceProperties2 =
                reinterpret_cast<pfn_vkGetPhysicalDeviceProperties2>(realFn);
        }
        LOGI("[Vulkan] vkGetInstanceProcAddr('vkGetPhysicalDeviceProperties2') "
             "INTERCEPTED! RealPtr=%p ==> Redirected to hook | Caller: %s",
             reinterpret_cast<void *>(realFn), callerStr.c_str());
        return reinterpret_cast<PFN_vkVoidFunction>(
            hook_vkGetPhysicalDeviceProperties2);
    }

    if (strcmp(pName, "vkGetPhysicalDeviceProperties2KHR") == 0) {
        if (realFn && !orig_vkGetPhysicalDeviceProperties2KHR) {
            orig_vkGetPhysicalDeviceProperties2KHR =
                reinterpret_cast<pfn_vkGetPhysicalDeviceProperties2KHR>(realFn);
        }
        LOGI("[Vulkan] "
             "vkGetInstanceProcAddr('vkGetPhysicalDeviceProperties2KHR') "
             "INTERCEPTED! RealPtr=%p ==> Redirected to hook | Caller: %s",
             reinterpret_cast<void *>(realFn), callerStr.c_str());
        return reinterpret_cast<PFN_vkVoidFunction>(
            hook_vkGetPhysicalDeviceProperties2KHR);
    }

    if (strcmp(pName, "vkGetDeviceProcAddr") == 0) {
        if (realFn && !orig_vkGetDeviceProcAddr) {
            orig_vkGetDeviceProcAddr =
                reinterpret_cast<pfn_vkGetDeviceProcAddr>(realFn);
        }
        LOGI("[Vulkan] vkGetInstanceProcAddr('vkGetDeviceProcAddr') "
             "INTERCEPTED! RealPtr=%p ==> Redirected to hook | Caller: %s",
             reinterpret_cast<void *>(realFn), callerStr.c_str());
        return reinterpret_cast<PFN_vkVoidFunction>(hook_vkGetDeviceProcAddr);
    }

    LOGD("[Vulkan] vkGetInstanceProcAddr(inst=%p, '%s') -> %p | Caller: %s",
         instance, pName, reinterpret_cast<void *>(realFn), callerStr.c_str());
    return realFn;
}

// ============================================================================
// 4. Android System Properties Hook Handlers (libc.so)
// ============================================================================

static bool isGpuSystemProperty(const char *name) {
    if (!name) return false;
    return (strcmp(name, "ro.hardware.egl") == 0 ||
            strcmp(name, "ro.hardware.vulkan") == 0 ||
            strcmp(name, "ro.board.platform") == 0 ||
            strcmp(name, "ro.hardware") == 0 ||
            strcmp(name, "ro.soc.model") == 0);
}

static int hook_system_property_get(const char *name, char *value) {
    const void *caller = __builtin_return_address(0);
    int len = orig_system_property_get ? orig_system_property_get(name, value)
                                       : 0;
    if (!name || !value) return len;

    if (isGpuSystemProperty(name)) {
        std::string callerStr = getCallerDetails(caller);
        LOGI("[SysProp] __system_property_get('%s') INTERCEPTED! Caller: %s | "
             "Original: '%s' ==> Spoofed: '%s'",
             name, callerStr.c_str(), value, SPOOF_GPU_NAME);
        strncpy(value, SPOOF_GPU_NAME, PROP_VALUE_MAX - 1);
        value[PROP_VALUE_MAX - 1] = '\0';
        return static_cast<int>(strlen(value));
    }

    return len;
}

struct PropCallbackWrapper {
    prop_read_cb_t orig_cb;
    void *orig_cookie;
    std::string caller;
};

static void wrapped_prop_read_cb(void *cookie, const char *name,
                                 const char *value, uint32_t serial) {
    auto *wrap = reinterpret_cast<PropCallbackWrapper *>(cookie);
    if (!wrap || !wrap->orig_cb) return;

    if (name && isGpuSystemProperty(name)) {
        LOGI("[SysProp] __system_property_read_callback('%s') INTERCEPTED! "
             "Caller: %s | Original: '%s' ==> Spoofed: '%s'",
             name, wrap->caller.c_str(), value ? value : "NULL",
             SPOOF_GPU_NAME);
        wrap->orig_cb(wrap->orig_cookie, name, SPOOF_GPU_NAME, serial);
        return;
    }

    wrap->orig_cb(wrap->orig_cookie, name, value, serial);
}

static void hook_system_property_read_callback(const prop_info *pi,
                                               prop_read_cb_t callback,
                                               void *cookie) {
    const void *caller = __builtin_return_address(0);
    if (!orig_system_property_read_callback) return;

    PropCallbackWrapper wrap{callback, cookie, getCallerDetails(caller)};
    orig_system_property_read_callback(pi, wrapped_prop_read_cb, &wrap);
}

// ============================================================================
// 5. Dynamic Linker Hooks: dlsym, dlopen, android_dlopen_ext
// ============================================================================

static void *hook_dlsym(void *handle, const char *symbol) {
    const void *caller = __builtin_return_address(0);
    void *realSym = orig_dlsym ? orig_dlsym(handle, symbol) : nullptr;
    if (!symbol) return realSym;

    std::string callerStr = getCallerDetails(caller);

    if (strcmp(symbol, "glGetString") == 0) {
        if (realSym && !orig_glGetString) {
            orig_glGetString = reinterpret_cast<pfn_glGetString>(realSym);
        }
        LOGI("[dlsym] Lookup('glGetString') INTERCEPTED! Real=%p ==> "
             "hook_glGetString | Caller: %s",
             realSym, callerStr.c_str());
        return reinterpret_cast<void *>(hook_glGetString);
    }

    if (strcmp(symbol, "glGetStringi") == 0) {
        if (realSym && !orig_glGetStringi) {
            orig_glGetStringi = reinterpret_cast<pfn_glGetStringi>(realSym);
        }
        LOGI("[dlsym] Lookup('glGetStringi') INTERCEPTED! Real=%p ==> "
             "hook_glGetStringi | Caller: %s",
             realSym, callerStr.c_str());
        return reinterpret_cast<void *>(hook_glGetStringi);
    }

    if (strcmp(symbol, "eglQueryString") == 0) {
        if (realSym && !orig_eglQueryString) {
            orig_eglQueryString =
                reinterpret_cast<pfn_eglQueryString>(realSym);
        }
        LOGI("[dlsym] Lookup('eglQueryString') INTERCEPTED! Real=%p ==> "
             "hook_eglQueryString | Caller: %s",
             realSym, callerStr.c_str());
        return reinterpret_cast<void *>(hook_eglQueryString);
    }

    if (strcmp(symbol, "eglGetProcAddress") == 0) {
        if (realSym && !orig_eglGetProcAddress) {
            orig_eglGetProcAddress =
                reinterpret_cast<pfn_eglGetProcAddress>(realSym);
        }
        LOGI("[dlsym] Lookup('eglGetProcAddress') INTERCEPTED! Real=%p ==> "
             "hook_eglGetProcAddress | Caller: %s",
             realSym, callerStr.c_str());
        return reinterpret_cast<void *>(hook_eglGetProcAddress);
    }

    if (strcmp(symbol, "vkGetInstanceProcAddr") == 0) {
        if (realSym && !orig_vkGetInstanceProcAddr) {
            orig_vkGetInstanceProcAddr =
                reinterpret_cast<pfn_vkGetInstanceProcAddr>(realSym);
        }
        LOGI("[dlsym] Lookup('vkGetInstanceProcAddr') INTERCEPTED! Real=%p ==> "
             "hook_vkGetInstanceProcAddr | Caller: %s",
             realSym, callerStr.c_str());
        return reinterpret_cast<void *>(hook_vkGetInstanceProcAddr);
    }

    if (strcmp(symbol, "vkGetDeviceProcAddr") == 0) {
        if (realSym && !orig_vkGetDeviceProcAddr) {
            orig_vkGetDeviceProcAddr =
                reinterpret_cast<pfn_vkGetDeviceProcAddr>(realSym);
        }
        LOGI("[dlsym] Lookup('vkGetDeviceProcAddr') INTERCEPTED! Real=%p ==> "
             "hook_vkGetDeviceProcAddr | Caller: %s",
             realSym, callerStr.c_str());
        return reinterpret_cast<void *>(hook_vkGetDeviceProcAddr);
    }

    if (strcmp(symbol, "vkGetPhysicalDeviceProperties") == 0) {
        if (realSym && !orig_vkGetPhysicalDeviceProperties) {
            orig_vkGetPhysicalDeviceProperties =
                reinterpret_cast<pfn_vkGetPhysicalDeviceProperties>(realSym);
        }
        LOGI("[dlsym] Lookup('vkGetPhysicalDeviceProperties') INTERCEPTED! "
             "Real=%p ==> hook | Caller: %s",
             realSym, callerStr.c_str());
        return reinterpret_cast<void *>(hook_vkGetPhysicalDeviceProperties);
    }

    if (strcmp(symbol, "vkGetPhysicalDeviceProperties2") == 0) {
        if (realSym && !orig_vkGetPhysicalDeviceProperties2) {
            orig_vkGetPhysicalDeviceProperties2 =
                reinterpret_cast<pfn_vkGetPhysicalDeviceProperties2>(realSym);
        }
        LOGI("[dlsym] Lookup('vkGetPhysicalDeviceProperties2') INTERCEPTED! "
             "Real=%p ==> hook | Caller: %s",
             realSym, callerStr.c_str());
        return reinterpret_cast<void *>(hook_vkGetPhysicalDeviceProperties2);
    }

    if (strcmp(symbol, "vkGetPhysicalDeviceProperties2KHR") == 0) {
        if (realSym && !orig_vkGetPhysicalDeviceProperties2KHR) {
            orig_vkGetPhysicalDeviceProperties2KHR =
                reinterpret_cast<pfn_vkGetPhysicalDeviceProperties2KHR>(
                    realSym);
        }
        LOGI("[dlsym] Lookup('vkGetPhysicalDeviceProperties2KHR') INTERCEPTED! "
             "Real=%p ==> hook | Caller: %s",
             realSym, callerStr.c_str());
        return reinterpret_cast<void *>(hook_vkGetPhysicalDeviceProperties2KHR);
    }

    if (strncmp(symbol, "gl", 2) == 0 || strncmp(symbol, "egl", 3) == 0 ||
        strncmp(symbol, "vk", 2) == 0) {
        LOGD("[dlsym] Graphics symbol queried: '%s' -> %p | Caller: %s", symbol,
             realSym, callerStr.c_str());
    }

    return realSym;
}

// Helper to immediately PLT-hook a newly dlopen'd library using ZygiskNextAPI
static void onNewLibraryLoaded(const char *filename, const char *apiUsed,
                               const std::string &callerStr) {
    if (!filename || !g_api || !g_hooks_installed.load()) return;

    struct ZnSymbolResolver *res = g_api->newSymbolResolver(filename, nullptr);
    if (!res) {
        LOGD("[%s] Loaded '%s' (Caller: %s) - no ZnSymbolResolver needed/found",
             apiUsed, filename, callerStr.c_str());
        return;
    }

    void *baseAddr = g_api->getBaseAddress(res);
    g_api->freeSymbolResolver(res);

    LOGI("[%s] Newly loaded library detected: '%s' (base=%p) | Caller: %s -> "
         "Applying ZygiskNextAPI pltHooks immediately!",
         apiUsed, filename, baseAddr, callerStr.c_str());

    if (baseAddr) {
        applyPltHooksToLibrary(filename, baseAddr);
    }
}

static void *hook_dlopen(const char *filename, int flag) {
    const void *caller = __builtin_return_address(0);
    std::string callerStr = getCallerDetails(caller);

    void *handle = orig_dlopen ? orig_dlopen(filename, flag) : nullptr;
    if (handle && filename) {
        onNewLibraryLoaded(filename, "dlopen", callerStr);
    }
    return handle;
}

static void *hook_android_dlopen_ext(const char *filename, int flags,
                                     const android_dlextinfo *extinfo) {
    const void *caller = __builtin_return_address(0);
    std::string callerStr = getCallerDetails(caller);

    void *handle =
        orig_android_dlopen_ext
            ? orig_android_dlopen_ext(filename, flags, extinfo)
            : nullptr;
    if (handle && filename) {
        onNewLibraryLoaded(filename, "android_dlopen_ext", callerStr);
    }
    return handle;
}

// ============================================================================
// 6. Core ZygiskNextAPI Hook Engine (newSymbolResolver + inlineHook + pltHook)
// ============================================================================

struct PltTarget {
    const char *symbol;
    void *hookFn;
    void **origOut;
};

static void applyPltHooksToLibrary(const char *libLabel, void *baseAddr) {
    if (!g_api || !baseAddr) return;

    // Avoid hooking our own module's base address
    Dl_info selfInfo{};
    if (dladdr(reinterpret_cast<const void *>(&applyPltHooksToLibrary),
               &selfInfo) &&
        selfInfo.dli_fbase == baseAddr) {
        LOGD("[PltEngine] Skipping self module image (%s at %p)", libLabel,
             baseAddr);
        return;
    }

    {
        std::lock_guard<std::mutex> lock(g_hook_mutex);
        if (g_plt_hooked_bases.count(baseAddr) > 0) {
            return;
        }
        g_plt_hooked_bases.insert(baseAddr);
    }

    PltTarget targets[] = {
        {"glGetString", reinterpret_cast<void *>(hook_glGetString),
         orig_glGetString ? nullptr
                          : reinterpret_cast<void **>(&orig_glGetString)},
        {"glGetStringi", reinterpret_cast<void *>(hook_glGetStringi),
         orig_glGetStringi ? nullptr
                           : reinterpret_cast<void **>(&orig_glGetStringi)},
        {"eglQueryString", reinterpret_cast<void *>(hook_eglQueryString),
         orig_eglQueryString ? nullptr
                             : reinterpret_cast<void **>(&orig_eglQueryString)},
        {"eglGetProcAddress", reinterpret_cast<void *>(hook_eglGetProcAddress),
         orig_eglGetProcAddress
             ? nullptr
             : reinterpret_cast<void **>(&orig_eglGetProcAddress)},
        {"vkGetPhysicalDeviceProperties",
         reinterpret_cast<void *>(hook_vkGetPhysicalDeviceProperties),
         orig_vkGetPhysicalDeviceProperties
             ? nullptr
             : reinterpret_cast<void **>(&orig_vkGetPhysicalDeviceProperties)},
        {"vkGetPhysicalDeviceProperties2",
         reinterpret_cast<void *>(hook_vkGetPhysicalDeviceProperties2),
         orig_vkGetPhysicalDeviceProperties2
             ? nullptr
             : reinterpret_cast<void **>(&orig_vkGetPhysicalDeviceProperties2)},
        {"vkGetPhysicalDeviceProperties2KHR",
         reinterpret_cast<void *>(hook_vkGetPhysicalDeviceProperties2KHR),
         orig_vkGetPhysicalDeviceProperties2KHR
             ? nullptr
             : reinterpret_cast<void **>(
                   &orig_vkGetPhysicalDeviceProperties2KHR)},
        {"vkGetInstanceProcAddr",
         reinterpret_cast<void *>(hook_vkGetInstanceProcAddr),
         orig_vkGetInstanceProcAddr
             ? nullptr
             : reinterpret_cast<void **>(&orig_vkGetInstanceProcAddr)},
        {"vkGetDeviceProcAddr",
         reinterpret_cast<void *>(hook_vkGetDeviceProcAddr),
         orig_vkGetDeviceProcAddr
             ? nullptr
             : reinterpret_cast<void **>(&orig_vkGetDeviceProcAddr)},
        {"dlsym", reinterpret_cast<void *>(hook_dlsym),
         orig_dlsym ? nullptr : reinterpret_cast<void **>(&orig_dlsym)},
        {"dlopen", reinterpret_cast<void *>(hook_dlopen),
         orig_dlopen ? nullptr : reinterpret_cast<void **>(&orig_dlopen)},
        {"android_dlopen_ext",
         reinterpret_cast<void *>(hook_android_dlopen_ext),
         orig_android_dlopen_ext
             ? nullptr
             : reinterpret_cast<void **>(&orig_android_dlopen_ext)},
        {"__system_property_get",
         reinterpret_cast<void *>(hook_system_property_get),
         orig_system_property_get
             ? nullptr
             : reinterpret_cast<void **>(&orig_system_property_get)},
        {"__system_property_read_callback",
         reinterpret_cast<void *>(hook_system_property_read_callback),
         orig_system_property_read_callback
             ? nullptr
             : reinterpret_cast<void **>(&orig_system_property_read_callback)},
    };

    int hookedInLib = 0;
    for (const auto &t : targets) {
        void *localOrig = nullptr;
        void **outPtr = t.origOut ? t.origOut : &localOrig;
        int rc = g_api->pltHook(baseAddr, t.symbol, t.hookFn, outPtr);
        if (rc == ZN_SUCCESS) {
            hookedInLib++;
            LOGI("[PltHook] ZN_SUCCESS: '%s' hooked in [%s] (base=%p, "
                 "orig=%p)",
                 t.symbol, libLabel ? libLabel : "unnamed", baseAddr, *outPtr);
        }
    }

    LOGD("[PltEngine] Scanned [%s] (base=%p) -> %d PLT entries replaced",
         libLabel ? libLabel : "unnamed", baseAddr, hookedInLib);
}

// Callback for dl_iterate_phdr to hook all loaded ELF images in memory
static int phdrIterateCallback(struct dl_phdr_info *info, size_t /*size*/,
                               void * /*data*/) {
    if (!info || !info->dlpi_addr) return 0;
    void *baseAddr = reinterpret_cast<void *>(info->dlpi_addr);
    const char *name =
        (info->dlpi_name && info->dlpi_name[0]) ? info->dlpi_name : "main_exec";
    applyPltHooksToLibrary(name, baseAddr);
    return 0;
}

// Helper to resolve a symbol via ZnSymbolResolver and install an inlineHook via ZygiskNextAPI
static void resolveAndInlineHook(const char *libName, const char *symName,
                                 void *hookFn, void **origOut) {
    if (!g_api) return;

    // Ensure the library is mapped in memory first
    void *dlHandle = dlopen(libName, RTLD_NOW | RTLD_NOLOAD);
    if (!dlHandle) {
        dlHandle = dlopen(libName, RTLD_LAZY);
    }

    struct ZnSymbolResolver *resolver =
        g_api->newSymbolResolver(libName, nullptr);
    if (!resolver) {
        LOGW("[InlineEngine] newSymbolResolver('%s', NULL) returned NULL "
             "(dlHandle=%p)",
             libName, dlHandle);
        return;
    }

    void *baseAddr = g_api->getBaseAddress(resolver);
    size_t symSize = 0;
    void *symAddr = g_api->symbolLookup(resolver, symName, false, &symSize);

    LOGI("[SymbolResolver] Lib='%s' (base=%p) | Symbol='%s' -> addr=%p, "
         "size=%zu bytes",
         libName, baseAddr, symName, symAddr, symSize);

    if (symAddr) {
        void *backup = nullptr;
        int rc = g_api->inlineHook(symAddr, hookFn, &backup);
        if (rc == ZN_SUCCESS) {
            if (origOut && !(*origOut)) {
                *origOut = backup;
            }
            LOGI("[InlineHook] ZN_SUCCESS: Hooked '%s!%s' at %p -> handler=%p "
                 "(trampoline=%p)",
                 libName, symName, symAddr, hookFn, backup);
        } else {
            LOGW("[InlineHook] ZN_FAILED (rc=%d) on '%s!%s' at %p "
                 "(may already be hooked or lacking execmem in sepolicy.rule). "
                 "Saving raw symbol address as fallback.",
                 rc, libName, symName, symAddr);
            if (origOut && !(*origOut)) {
                *origOut = symAddr;
            }
        }
    } else {
        LOGW("[SymbolResolver] Symbol '%s' not found in '%s'", symName,
             libName);
    }

    g_api->freeSymbolResolver(resolver);
}

// Symbol walker callback to log all graphics/driver symbols in a library
static bool symbolDiagnosticWalker(const char *name, void *addr, size_t size,
                                   void *data) {
    const char *libLabel = reinterpret_cast<const char *>(data);
    if (!name) return true;

    if (strstr(name, "GetString") != nullptr ||
        strstr(name, "PhysicalDeviceProperties") != nullptr ||
        strstr(name, "QueryString") != nullptr ||
        strstr(name, "GetProcAddr") != nullptr) {
        LOGD("[forEachSymbols][%s] Symbol='%s' | Addr=%p | Size=%zu", libLabel,
             name, addr, size);
    }
    return true;
}

static void inspectLibrarySymbolsDeep(const char *libName) {
    if (!g_api) return;
    struct ZnSymbolResolver *resolver =
        g_api->newSymbolResolver(libName, nullptr);
    if (!resolver) return;

    LOGI("[forEachSymbols] Enumerating matching graphics symbols in '%s' "
         "(base=%p)...",
         libName, g_api->getBaseAddress(resolver));
    g_api->forEachSymbols(resolver, symbolDiagnosticWalker,
                          const_cast<char *>(libName));
    g_api->freeSymbolResolver(resolver);
}

// ============================================================================
// Master Installation Routine (Runs Once Inside com.yassernull.test)
// ============================================================================

static void installAllGpuHooks(const char *triggerSource) {
    bool expected = false;
    if (!g_hooks_installed.compare_exchange_strong(expected, true)) {
        LOGD("[Install] Hooks already installed, skipping duplicate trigger "
             "from %s",
             triggerSource);
        return;
    }

    LOGI("====================================================================");
    LOGI("[Install] ACTIVATING RTX GPU SPOOFER FOR '%s'!", TARGET_PACKAGE);
    LOGI("          Trigger Source : %s", triggerSource);
    LOGI("          Process Name   : %s", readCurrentProcessName().c_str());
    LOGI("          PID / UID      : %d / %d", getpid(), getuid());
    LOGI("          Target GPU     : %s", SPOOF_GPU_NAME);
    LOGI("====================================================================");

    // Phase 1: Deep symbol inspection via api->forEachSymbols
    LOGI("--- [Phase 1] Deep Symbol Table Inspection (api->forEachSymbols) ---");
    inspectLibrarySymbolsDeep("libGLESv2.so");
    inspectLibrarySymbolsDeep("libEGL.so");
    inspectLibrarySymbolsDeep("libvulkan.so");

    // Phase 2: Global Inline Hooks via api->newSymbolResolver + api->inlineHook
    LOGI("--- [Phase 2] Installing Global Inline Hooks (api->inlineHook) ---");
    resolveAndInlineHook("libGLESv2.so", "glGetString",
                         reinterpret_cast<void *>(hook_glGetString),
                         reinterpret_cast<void **>(&orig_glGetString));
    resolveAndInlineHook("libGLESv2.so", "glGetStringi",
                         reinterpret_cast<void *>(hook_glGetStringi),
                         reinterpret_cast<void **>(&orig_glGetStringi));
    resolveAndInlineHook("libGLESv1_CM.so", "glGetString",
                         reinterpret_cast<void *>(hook_glGetString_v1),
                         reinterpret_cast<void **>(&orig_glGetString_v1));

    resolveAndInlineHook("libEGL.so", "eglQueryString",
                         reinterpret_cast<void *>(hook_eglQueryString),
                         reinterpret_cast<void **>(&orig_eglQueryString));
    resolveAndInlineHook("libEGL.so", "eglGetProcAddress",
                         reinterpret_cast<void *>(hook_eglGetProcAddress),
                         reinterpret_cast<void **>(&orig_eglGetProcAddress));

    resolveAndInlineHook(
        "libvulkan.so", "vkGetPhysicalDeviceProperties",
        reinterpret_cast<void *>(hook_vkGetPhysicalDeviceProperties),
        reinterpret_cast<void **>(&orig_vkGetPhysicalDeviceProperties));
    resolveAndInlineHook(
        "libvulkan.so", "vkGetPhysicalDeviceProperties2",
        reinterpret_cast<void *>(hook_vkGetPhysicalDeviceProperties2),
        reinterpret_cast<void **>(&orig_vkGetPhysicalDeviceProperties2));
    resolveAndInlineHook(
        "libvulkan.so", "vkGetPhysicalDeviceProperties2KHR",
        reinterpret_cast<void *>(hook_vkGetPhysicalDeviceProperties2KHR),
        reinterpret_cast<void **>(&orig_vkGetPhysicalDeviceProperties2KHR));
    resolveAndInlineHook("libvulkan.so", "vkGetInstanceProcAddr",
                         reinterpret_cast<void *>(hook_vkGetInstanceProcAddr),
                         reinterpret_cast<void **>(&orig_vkGetInstanceProcAddr));
    resolveAndInlineHook("libvulkan.so", "vkGetDeviceProcAddr",
                         reinterpret_cast<void *>(hook_vkGetDeviceProcAddr),
                         reinterpret_cast<void **>(&orig_vkGetDeviceProcAddr));

    resolveAndInlineHook("libc.so", "__system_property_get",
                         reinterpret_cast<void *>(hook_system_property_get),
                         reinterpret_cast<void **>(&orig_system_property_get));
    resolveAndInlineHook(
        "libc.so", "__system_property_read_callback",
        reinterpret_cast<void *>(hook_system_property_read_callback),
        reinterpret_cast<void **>(&orig_system_property_read_callback));

    resolveAndInlineHook("libdl.so", "dlsym",
                         reinterpret_cast<void *>(hook_dlsym),
                         reinterpret_cast<void **>(&orig_dlsym));
    resolveAndInlineHook("libdl.so", "dlopen",
                         reinterpret_cast<void *>(hook_dlopen),
                         reinterpret_cast<void **>(&orig_dlopen));
    resolveAndInlineHook("libdl.so", "android_dlopen_ext",
                         reinterpret_cast<void *>(hook_android_dlopen_ext),
                         reinterpret_cast<void **>(&orig_android_dlopen_ext));

    // Phase 3: Per-Library PLT Hooks across all loaded ELF images via api->pltHook
    LOGI("--- [Phase 3] Installing Per-Library PLT Hooks (api->pltHook) ---");
    dl_iterate_phdr(phdrIterateCallback, nullptr);

    LOGI("====================================================================");
    LOGI("[Install] ALL ZYGISK NEXT HOOKS ACTIVE! Total ELF images scanned: %zu",
         g_plt_hooked_bases.size());
    LOGI("====================================================================");
}

// ============================================================================
// 7. Process Specialization Interceptors (HyperOS Runtime & SELinux Context)
// ============================================================================

// Path B: HyperOS Rust Runtime Specialization Callback (ZygiskNextHyosModule)
static void onHyosAppSpecialized(const struct ZnHyosAppSpecializeArgs *args) {
    if (!args) return;
    LOGD("[HyosRuntime] onAppSpecialized: pkg='%s', proc='%s', se_info='%s'",
         args->package_name ? args->package_name : "NULL",
         args->process_name ? args->process_name : "NULL",
         args->se_info ? args->se_info : "NULL");

    if (isTargetProcessName(args->package_name) ||
        isTargetProcessName(args->process_name)) {
        LOGI("[HyosRuntime] TARGET MATCHED ('%s') in onAppSpecialized!",
             args->package_name);
        installAllGpuHooks("ZygiskNextHyosModule::onAppSpecialized");
    }
}

static const struct ZygiskNextHyosModule g_hyos_module = {
    .target_api_version = ZYGISK_NEXT_HYOS_API_VERSION,
    .onAppSpecialized = onHyosAppSpecialized,
};

// Path C: SELinux App Context Specialization Hook (for fork-based spawners)
static int hook_selinux_android_setcontext(uid_t uid, bool isSystemServer,
                                           const char *seinfo,
                                           const char *pkgname) {
    int rc = orig_selinux_android_setcontext
                 ? orig_selinux_android_setcontext(uid, isSystemServer, seinfo,
                                                   pkgname)
                 : 0;

    if (pkgname && isTargetProcessName(pkgname)) {
        LOGI("[SELinuxHook] selinux_android_setcontext detected target "
             "pkgname='%s' (uid=%u)!",
             pkgname, uid);
        installAllGpuHooks("selinux_android_setcontext");
    }
    return rc;
}

// ============================================================================
// 8. Zygisk Next Module Entry Point (`zn_module`)
// ============================================================================

static void onModuleLoaded(void *self_handle,
                           const struct ZygiskNextAPI *api) {
    g_self_handle = self_handle;
    g_api = api;

    std::string cmdline = readCurrentProcessName();

    LOGI("====================================================================");
    LOGI("[ZN_Init] onModuleLoaded() invoked!");
    LOGI("          API Version : %d (ZYGISK_NEXT_API_VERSION)",
         ZYGISK_NEXT_API_VERSION);
    LOGI("          self_handle : %p | api_ptr : %p", self_handle, api);
    LOGI("          Current PID : %d | UID : %d", getpid(), getuid());
    LOGI("          Cmdline     : '%s'", cmdline.c_str());
    LOGI("====================================================================");

    if (!api) {
        LOGE("[ZN_Init] CRITICAL: ZygiskNextAPI pointer is NULL!");
        return;
    }

    // 1. Check if we are already loaded directly inside com.yassernull.test
    if (isTargetProcessName(cmdline.c_str())) {
        LOGI("[ZN_Init] Process cmdline matches target '%s' directly!",
             TARGET_PACKAGE);
        installAllGpuHooks("onModuleLoaded(direct_cmdline_match)");
        return;
    }

    // 2. Check if current process exposes HyperOS Rust Runtime (getRuntime)
    if (api->getRuntime) {
        const struct ZygiskNextRuntime *rt = api->getRuntime();
        if (rt) {
            LOGI("[ZN_Init] getRuntime() returned type=%d, api_version=%d",
                 (int)rt->type, rt->api_version);
            if (rt->type == ZN_RUNTIME_HYOS &&
                rt->api_version >= ZYGISK_NEXT_HYOS_API_VERSION) {
                int regRc = rt->registerModule(&g_hyos_module);
                LOGI("[ZN_Init] Registered ZygiskNextHyosModule -> rc=%d "
                     "(0=ZN_SUCCESS)",
                     regRc);
            }
        } else {
            LOGD("[ZN_Init] getRuntime() returned NULL (standard native "
                 "process)");
        }
    }

    // 3. Hook selinux_android_setcontext in libselinux.so in case this process
    //    is a spawner that forks and specializes into com.yassernull.test
    resolveAndInlineHook(
        "libselinux.so", "selinux_android_setcontext",
        reinterpret_cast<void *>(hook_selinux_android_setcontext),
        reinterpret_cast<void **>(&orig_selinux_android_setcontext));

    // 4. If injected into a dedicated native test binary or surfaceflinger/hw
    //    service via zn_modules.txt, uncomment below to force-install hooks
    //    unconditionally:
    // installAllGpuHooks("onModuleLoaded(unconditional)");
}

// Export the required `zn_module` symbol as declared in `zygisk_next_api.h`
extern "C" __attribute__((visibility("default"), unused))
struct ZygiskNextModule zn_module = {
    .target_api_version = ZYGISK_NEXT_API_VERSION,
    .onModuleLoaded = onModuleLoaded,
};

/*
===============================================================================
BUILD & CONFIGURATION FILES FOR ZYGISK NEXT API (zygisk_next_api.h)
===============================================================================

1. CMakeLists.txt:
-------------------------------------------------------------------------------
cmake_minimum_required(VERSION 3.18)
project(rtx_gpu_spoof LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(rtx_gpu_spoof SHARED
    rtx_gpu_spoof_zygisk.cpp
)

target_include_directories(rtx_gpu_spoof PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

find_library(LOG_LIB log)
find_library(DL_LIB dl)

target_link_libraries(rtx_gpu_spoof
    ${LOG_LIB}
    ${DL_LIB}
)

# Keep zn_module exported with default visibility while hiding internal symbols
set_target_properties(rtx_gpu_spoof PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    C_VISIBILITY_PRESET hidden
    LINK_FLAGS "-Wl,--exclude-libs,ALL"
)

2. sepolicy.rule (IMPORTANT for ZygiskNextAPI::inlineHook!):
-------------------------------------------------------------------------------
# Zygisk Next's built-in inlineHook requires execmem permission in the target's
# SELinux domain:
allow untrusted_app self process execmem
allow untrusted_app_all self process execmem
allow platform_app self process execmem
allow system_app self process execmem

3. module.prop:
-------------------------------------------------------------------------------
===============================================================================
*/
```