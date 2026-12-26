#include <GLES2/gl2.h>
#include <EGL/egl.h>
#include <vulkan/vulkan.h>
#include <android/log.h>
#include <dlfcn.h>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#include <utility>
#include <cstdlib>
#include <cstdio>
#include <cerrno>
#include "hook.h"
#include "screen.h"
#include "private_vulkan.h"
#include "engine.h"

namespace {
// Configured once before guest code starts. Never change storage returned to a driver caller.
std::string gpuName, gpuVendor, glVersion, glslVersion, eglVersion;
std::unordered_map<std::string, std::string> options;
int glMajor = -1, glMinor = 0, eglMajor = -1, eglMinor = 0;
std::string setting(const char* key) {
    auto found = options.find(key);
    if (found == options.end() || found->second == "Default" || found->second == "Custom") return "";
    return found->second;
}
bool uintSetting(const char* key, uint32_t& result) {
    std::string text = setting(key);
    if (text.empty() || text[0] == '-' || text[0] == '+') return false;
    char* end = nullptr;
    errno = 0;
    unsigned long long value =
        std::strtoull(text.c_str(), &end, text.compare(0, 2, "0x") == 0 || text.compare(0, 2, "0X") == 0 ? 16 : 10);
    if (errno || end == text.c_str() || *end || value > UINT32_MAX) return false;
    result = static_cast<uint32_t>(value);
    return true;
}
bool versionSetting(const char* key, uint32_t& value, int* majorOut = nullptr, int* minorOut = nullptr) {
    std::string text = setting(key);
    unsigned major = 0, minor = 0, patch = 0;
    if (text.empty() || text[0] < '0' || text[0] > '9') return false;
    for (char character : text)
        if ((character < '0' || character > '9') && character != '.') return false;
    int consumed = 0;
    int count = std::sscanf(text.c_str(), "%u.%u.%u%n", &major, &minor, &patch, &consumed);
    if (count == 2) std::sscanf(text.c_str(), "%u.%u%n", &major, &minor, &consumed);
    if (count < 2 || consumed != static_cast<int>(text.size()) || major > 127 || minor > 1023 || patch > 4095)
        return false;
    value = VK_MAKE_VERSION(major, minor, patch);
    if (majorOut) *majorOut = static_cast<int>(major);
    if (minorOut) *minorOut = static_cast<int>(minor);
    return true;
}
bool configured = false;
using GetString = const GLubyte* (*)(GLenum);
GetString originalGl = nullptr;
GetString originalGl1 = nullptr;
GetString originalGl3 = nullptr;  // libGLESv3, on phones where it is a library of its own
using GetInteger = void (*)(GLenum, GLint*);
GetInteger originalInteger = nullptr;
GetInteger originalInteger1 = nullptr;
GetInteger originalInteger3 = nullptr;
PFNEGLGETPROCADDRESSPROC originalEglProc = nullptr;
PFNEGLQUERYSTRINGPROC originalEglQuery = nullptr;
PFNEGLINITIALIZEPROC originalEglInitialize = nullptr;
PFN_vkEnumerateInstanceVersion originalVkVersion = nullptr;
PFN_vkGetPhysicalDeviceProperties originalVkProperties = nullptr;
PFN_vkGetPhysicalDeviceProperties2 originalVkProperties2 = nullptr;
PFN_vkGetPhysicalDeviceProperties2KHR originalVkProperties2Khr = nullptr;
PFN_vkGetInstanceProcAddr originalVkProc = nullptr;
PFN_vkGetDeviceProcAddr originalVkDeviceProc = nullptr;

const GLubyte* renderer(GetString original, GLenum name) {
    const GLubyte* value = original(name);
    if (name == GL_RENDERER && value != nullptr && !gpuName.empty()) {
        __android_log_print(ANDROID_LOG_INFO, "VirtualGpu", "GL_RENDERER: %s -> %s", value, gpuName.c_str());
        return reinterpret_cast<const GLubyte*>(gpuName.c_str());
    }
    if (value && name == GL_VENDOR && !gpuVendor.empty()) return reinterpret_cast<const GLubyte*>(gpuVendor.c_str());
    if (value && name == GL_VERSION && !glVersion.empty()) return reinterpret_cast<const GLubyte*>(glVersion.c_str());
    if (value && name == GL_SHADING_LANGUAGE_VERSION && !glslVersion.empty())
        return reinterpret_cast<const GLubyte*>(glslVersion.c_str());
    return value;
}
// The raster hooks' part of the same calls, by GLES library: a function takes one inline hook.
GetInteger nextInteger = nullptr, nextInteger1 = nullptr, nextInteger3 = nullptr;
void getInteger(GetInteger next, GetInteger original, GLenum name, GLint* value) {
    (next ? next : original)(name, value);
    if (value && glMajor >= 0 && originalGl && originalGl(GL_VERSION)) {
        if (name == 0x821B) *value = glMajor;
        if (name == 0x821C) *value = glMinor;
    }
}
void glInteger(GLenum name, GLint* value) { getInteger(nextInteger, originalInteger, name, value); }
void glInteger1(GLenum name, GLint* value) { getInteger(nextInteger1, originalInteger1, name, value); }
void glInteger3(GLenum name, GLint* value) { getInteger(nextInteger3, originalInteger3, name, value); }
const GLubyte* glString(GLenum name) { return renderer(originalGl, name); }
const GLubyte* glString1(GLenum name) { return renderer(originalGl1, name); }
const GLubyte* glString3(GLenum name) { return renderer(originalGl3, name); }
const char* eglQuery(EGLDisplay display, EGLint name);
EGLBoolean hookEglInitialize(EGLDisplay display, EGLint* major, EGLint* minor);

__eglMustCastToProperFunctionPointerType eglProc(const char* name) {
    auto result = originalEglProc(name);
    if (result && name && std::strcmp(name, "glGetString") == 0 && originalGl) {
        return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(glString);
    }
    if (result && name && std::strcmp(name, "glGetIntegerv") == 0 && originalInteger)
        return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(glInteger);
    if (result && name && std::strcmp(name, "eglQueryString") == 0 && originalEglQuery)
        return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(eglQuery);
    if (result && name && std::strcmp(name, "eglInitialize") == 0 && originalEglInitialize)
        return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(hookEglInitialize);
    return reinterpret_cast<__eglMustCastToProperFunctionPointerType>(
        virtualScreenProc(name, reinterpret_cast<void*>(result)));
}
const char* eglQuery(EGLDisplay display, EGLint name) {
    const char* value = originalEglQuery(display, name);
    if (value && name == EGL_VERSION && !eglVersion.empty()) return eglVersion.c_str();
    if (value && name == EGL_VENDOR && !gpuVendor.empty()) return gpuVendor.c_str();
    return value;
}
EGLBoolean hookEglInitialize(EGLDisplay display, EGLint* major, EGLint* minor) {
    EGLBoolean result = originalEglInitialize(display, major, minor);
    if (result && eglMajor >= 0) {
        if (major) *major = eglMajor;
        if (minor) *minor = eglMinor;
    }
    return result;
}
VkResult vkVersion(uint32_t* version) {
    VkResult result = originalVkVersion(version);
    uint32_t configuredVersion;
    if (result == VK_SUCCESS && version && versionSetting("VULKAN_VERSION", configuredVersion))
        *version = configuredVersion;
    return result;
}
void driverProperties(void* chain) {
    auto* node = static_cast<VkBaseOutStructure*>(chain);
    for (int depth = 0; node && depth < 32; ++depth, node = node->pNext) {
        if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES) {
            auto* driver = reinterpret_cast<VkPhysicalDeviceDriverProperties*>(node);
            std::string name = setting("DRIVER_NAME"), info = setting("DRIVER_INFO");
            if (!name.empty()) {
                std::strncpy(driver->driverName, name.c_str(), VK_MAX_DRIVER_NAME_SIZE - 1);
                driver->driverName[VK_MAX_DRIVER_NAME_SIZE - 1] = '\0';
            }
            if (!info.empty()) {
                std::strncpy(driver->driverInfo, info.c_str(), VK_MAX_DRIVER_INFO_SIZE - 1);
                driver->driverInfo[VK_MAX_DRIVER_INFO_SIZE - 1] = '\0';
            }
        }
    }
}

void renameDevice(VkPhysicalDeviceProperties* properties) {
    if (!properties) return;
    if (!gpuName.empty()) {
        __android_log_print(ANDROID_LOG_INFO, "VirtualGpu", "Vulkan deviceName: %s -> %s", properties->deviceName,
                            gpuName.c_str());
        std::strncpy(properties->deviceName, gpuName.c_str(), VK_MAX_PHYSICAL_DEVICE_NAME_SIZE - 1);
        properties->deviceName[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE - 1] = '\0';
    }
    uint32_t value;
    if (uintSetting("VENDOR_ID", value))
        properties->vendorID = value;
    else {
        static const std::unordered_map<std::string, uint32_t> vendors = {{"Qualcomm", 0x5143},
                                                                          {"ARM", 0x13B5},
                                                                          {"Imagination Technologies", 0x1010},
                                                                          {"NVIDIA Corporation", 0x10DE},
                                                                          {"Advanced Micro Devices, Inc.", 0x1002},
                                                                          {"Intel", 0x8086},
                                                                          {"Samsung", 0x144D},
                                                                          {"Apple", 0x106B},
                                                                          {"Broadcom", 0x14E4},
                                                                          {"Vivante Corporation", 0x7A05}};
        auto vendor = vendors.find(gpuVendor);
        if (vendor != vendors.end()) properties->vendorID = vendor->second;
    }
    if (uintSetting("DEVICE_ID", value)) properties->deviceID = value;
    if (versionSetting("VULKAN_VERSION", value)) properties->apiVersion = value;
    if (uintSetting("DRIVER_VERSION", value) || versionSetting("DRIVER_VERSION", value))
        properties->driverVersion = value;
    std::string type = setting("GPU_TYPE");
    if (type == "Other") properties->deviceType = VK_PHYSICAL_DEVICE_TYPE_OTHER;
    if (type == "Integrated GPU") properties->deviceType = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
    if (type == "Discrete GPU") properties->deviceType = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    if (type == "Virtual GPU") properties->deviceType = VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU;
    if (type == "CPU") properties->deviceType = VK_PHYSICAL_DEVICE_TYPE_CPU;
}
void vkProperties(VkPhysicalDevice device, VkPhysicalDeviceProperties* properties) {
    originalVkProperties(device, properties);
    renameDevice(properties);
}
void vkProperties2(VkPhysicalDevice device, VkPhysicalDeviceProperties2* properties) {
    originalVkProperties2(device, properties);
    if (properties) {
        renameDevice(&properties->properties);
        driverProperties(properties->pNext);
    }
}
void vkProperties2Khr(VkPhysicalDevice device, VkPhysicalDeviceProperties2* properties) {
    originalVkProperties2Khr(device, properties);
    if (properties) {
        renameDevice(&properties->properties);
        driverProperties(properties->pNext);
    }
}
PFN_vkVoidFunction vkDeviceProc(VkDevice device, const char* name);
PFN_vkVoidFunction vkProc(VkInstance instance, const char* name) {
    auto result = originalVkProc(instance, name);
    if (!result || !name) return result;
    if (std::strcmp(name, "vkEnumerateInstanceVersion") == 0 && originalVkVersion)
        return reinterpret_cast<PFN_vkVoidFunction>(vkVersion);
    // A game that loads its device functions through the instance (ash/wgpu:
    // Starling) took the driver's resolver, and with it a vkCreateSwapchainKHR
    // and vkQueuePresentKHR that bypass ours: its frames went uncounted, so
    // the FPS counter showed only generated frames.
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0) {
        if (!originalVkDeviceProc) originalVkDeviceProc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(result);
        return reinterpret_cast<PFN_vkVoidFunction>(vkDeviceProc);
    }
    return reinterpret_cast<PFN_vkVoidFunction>(virtualVulkanProc(name, reinterpret_cast<void*>(result)));
}

PFN_vkVoidFunction vkDeviceProc(VkDevice device, const char* name) {
    return reinterpret_cast<PFN_vkVoidFunction>(
        virtualScreenProc(name, reinterpret_cast<void*>(originalVkDeviceProc(device, name))));
}

template <typename Function>
bool hook(void* library, const char* symbol, void* replacement, Function* original) {
    void* target = library ? dlsym(library, symbol) : nullptr;
    if (!target) return false;
    int result = robian::engine::hookFunction(target, replacement, reinterpret_cast<void**>(original));
    __android_log_print(result == 0 ? ANDROID_LOG_INFO : ANDROID_LOG_ERROR, "VirtualGpu", "Hook %s: %d", symbol,
                        result);
    if (result != 0) *original = nullptr;
    return result == 0;
}
}  // namespace

bool chainGlGetIntegerv(int library, GetInteger replacement, GetInteger* original) {
    GetInteger hooked = library == 1 ? originalInteger1 : library == 3 ? originalInteger3 : originalInteger;
    if (!hooked) return false;
    *original = hooked;
    (library == 1 ? nextInteger1 : library == 3 ? nextInteger3 : nextInteger) = replacement;
    return true;
}

void* virtualVulkanProc(const char* name, void* resolved) {
    if (std::strcmp(name, "vkGetPhysicalDeviceProperties") == 0 && originalVkProperties)
        return reinterpret_cast<void*>(vkProperties);
    if (std::strcmp(name, "vkGetPhysicalDeviceProperties2") == 0 && originalVkProperties2)
        return reinterpret_cast<void*>(vkProperties2);
    if (std::strcmp(name, "vkGetPhysicalDeviceProperties2KHR") == 0 && originalVkProperties2Khr)
        return reinterpret_cast<void*>(vkProperties2Khr);
    return virtualScreenProc(name, resolved);
}

void installVirtualGraphicsResolvers() {
    initializeVirtualShortHooks();
    static bool installed = false;
    if (installed) return;
    installed = true;
    void* egl = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
    hook(egl, "eglGetProcAddress", reinterpret_cast<void*>(eglProc), &originalEglProc);
    void* vk = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    hook(vk, "vkGetInstanceProcAddr", reinterpret_cast<void*>(vkProc), &originalVkProc);
    hook(vk, "vkGetDeviceProcAddr", reinterpret_cast<void*>(vkDeviceProc), &originalVkDeviceProc);
    installPrivateVulkan();
}

namespace robian::engine {
void setGpuConfig(const std::vector<std::pair<std::string, std::string>>& values) {
    if (configured) return;
    for (const auto& [key, value] : values) options[key] = value;
    configured = true;
    bool enabled = false;
    for (const auto& option : options)
        if (!setting(option.first.c_str()).empty()) enabled = true;
    if (!enabled) return;
    gpuName = setting("GPU_NAME");
    gpuVendor = setting("GPU_VENDOR");
    uint32_t version;
    if (versionSetting("OPENGL_ES_VERSION", version, &glMajor, &glMinor))
        glVersion = "OpenGL ES " + setting("OPENGL_ES_VERSION");
    if (!setting("GLSL_VERSION").empty()) glslVersion = "OpenGL ES GLSL ES " + setting("GLSL_VERSION");
    if (versionSetting("EGL_VERSION", version, &eglMajor, &eglMinor)) eglVersion = setting("EGL_VERSION");

    initializeVirtualShortHooks();
    // Keep public graphics libraries loaded for the lifetime of the guest.
    void* gl = dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL);
    void* gl1 = dlopen("libGLESv1_CM.so", RTLD_NOW | RTLD_LOCAL);
    void* gl3 = dlopen("libGLESv3.so", RTLD_NOW | RTLD_LOCAL);
    hook(gl, "glGetString", reinterpret_cast<void*>(glString), &originalGl);
    if (gl1 && (!gl || dlsym(gl1, "glGetString") != dlsym(gl, "glGetString")))
        hook(gl1, "glGetString", reinterpret_cast<void*>(glString1), &originalGl1);
    if (gl3 && (!gl || dlsym(gl3, "glGetString") != dlsym(gl, "glGetString")))
        hook(gl3, "glGetString", reinterpret_cast<void*>(glString3), &originalGl3);
    hook(gl, "glGetIntegerv", reinterpret_cast<void*>(glInteger), &originalInteger);
    if (gl1 && (!gl || dlsym(gl1, "glGetIntegerv") != dlsym(gl, "glGetIntegerv")))
        hook(gl1, "glGetIntegerv", reinterpret_cast<void*>(glInteger1), &originalInteger1);
    if (gl3 && (!gl || dlsym(gl3, "glGetIntegerv") != dlsym(gl, "glGetIntegerv")))
        hook(gl3, "glGetIntegerv", reinterpret_cast<void*>(glInteger3), &originalInteger3);
    void* egl = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
    installVirtualGraphicsResolvers();
    hook(egl, "eglQueryString", reinterpret_cast<void*>(eglQuery), &originalEglQuery);
    hook(egl, "eglInitialize", reinterpret_cast<void*>(hookEglInitialize), &originalEglInitialize);

    void* vk = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    hook(vk, "vkGetPhysicalDeviceProperties", reinterpret_cast<void*>(vkProperties), &originalVkProperties);
    hook(vk, "vkGetPhysicalDeviceProperties2", reinterpret_cast<void*>(vkProperties2), &originalVkProperties2);
    if (vk && dlsym(vk, "vkGetPhysicalDeviceProperties2KHR") == dlsym(vk, "vkGetPhysicalDeviceProperties2")) {
        originalVkProperties2Khr = originalVkProperties2;
    } else {
        hook(vk, "vkGetPhysicalDeviceProperties2KHR", reinterpret_cast<void*>(vkProperties2Khr),
             &originalVkProperties2Khr);
        if (!originalVkProperties2Khr) originalVkProperties2Khr = originalVkProperties2;
    }
    hook(vk, "vkEnumerateInstanceVersion", reinterpret_cast<void*>(vkVersion), &originalVkVersion);
    __android_log_print(ANDROID_LOG_INFO, "VirtualGpu", "Guest GPU name configured: %s", gpuName.c_str());
}
}  // namespace robian::engine
