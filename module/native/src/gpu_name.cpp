#include "gpu_name.h"
#include "gpu_versions.h"
#include "settings.h"
#include "hooks.h"
#include "log.h"
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <vulkan/vulkan.h>
#include <atomic>
#include <cstring>

namespace rtx {
namespace gpu_detail {
Original<decltype(&glGetString)> orig_glGetString, orig_glGetString_v1;
Original<decltype(&glGetIntegerv)> orig_glGetIntegerv;
Original<decltype(&eglQueryString)> orig_eglQueryString;
Original<decltype(&eglInitialize)> orig_eglInitialize;
Original<PFN_vkGetPhysicalDeviceProperties> orig_vkGetPhysicalDeviceProperties;
Original<PFN_vkGetPhysicalDeviceProperties2> orig_vkGetPhysicalDeviceProperties2;
Original<PFN_vkGetPhysicalDeviceProperties2KHR> orig_vkGetPhysicalDeviceProperties2KHR;
Original<PFN_vkEnumerateInstanceVersion> orig_vkEnumerateInstanceVersion;
std::atomic<uint32_t> logged{0};

const GLubyte *identityString(decltype(&glGetString) original, GLenum name) {
    const GLubyte *value = original ? original(name) : nullptr;
    if (!value) return nullptr;
    const auto &s = settings();
    const char *spoof = nullptr;
    uint32_t field = 0;
    if (name == GL_RENDERER && (s.fields & GpuName)) { spoof = s.gpuName; field = GpuName; }
    if (name == GL_VENDOR && (s.fields & GpuVendor)) { spoof = s.gpuVendor; field = GpuVendor; }
    if (spoof) {
        if (!(logged.fetch_or(field) & field))
            RTX_INFO("[OpenGL] %s: '%s' -> '%s'", name == GL_RENDERER ? "renderer" : "vendor", value, spoof);
        return reinterpret_cast<const GLubyte *>(spoof);
    }
    if (name == GL_VERSION || name == GL_SHADING_LANGUAGE_VERSION)
        return reinterpret_cast<const GLubyte *>(reportedGlVersion(reinterpret_cast<const char *>(value), name == GL_SHADING_LANGUAGE_VERSION));
    return value;
}
const GLubyte *hook_glGetString(GLenum name) { return identityString(orig_glGetString.get(), name); }
const GLubyte *hook_glGetString_v1(GLenum name) { return identityString(orig_glGetString_v1.get(), name); }
void hook_glGetIntegerv(GLenum name, GLint *value) {
    auto original = orig_glGetIntegerv.get();
    if (!original) return;
    original(name, value);
    if (!value || (name != GL_MAJOR_VERSION && name != GL_MINOR_VERSION)) return;
    auto string = orig_glGetString.get();
    const auto *real = string ? string(GL_VERSION) : nullptr;
    int selected = 0;
    if (reportedGlInteger(reinterpret_cast<const char *>(real), name, selected)) *value = selected;
}
const char *hook_eglQueryString(EGLDisplay display, EGLint name) {
    auto original = orig_eglQueryString.get();
    const char *value = original ? original(display, name) : nullptr;
    if (!value) return nullptr;
    if (name == EGL_VENDOR && (settings().fields & GpuVendor)) return settings().gpuVendor;
    return name == EGL_VERSION ? reportedEglVersion(value) : value;
}
EGLBoolean hook_eglInitialize(EGLDisplay display, EGLint *major, EGLint *minor) {
    auto original = orig_eglInitialize.get();
    if (!original) return EGL_FALSE;
    EGLint realMajor = 0, realMinor = 0;
    EGLBoolean result = original(display, &realMajor, &realMinor);
    if (result == EGL_TRUE) {
        reportedEglNumbers(realMajor, realMinor);
        if (major) *major = realMajor;
        if (minor) *minor = realMinor;
    }
    return result;
}
void spoofProperties(VkPhysicalDeviceProperties *properties) {
    if (!properties) return;
    const auto &s = settings();
    if (s.fields & GpuName) {
        if (!(logged.fetch_or(0x80000000u) & 0x80000000u))
            RTX_INFO("[Vulkan] deviceName '%s' -> '%s'", properties->deviceName, s.gpuName);
        std::strncpy(properties->deviceName, s.gpuName, sizeof(properties->deviceName) - 1);
        properties->deviceName[sizeof(properties->deviceName) - 1] = 0;
    }
    if (s.fields & VendorId) properties->vendorID = s.vendorId;
    if (s.fields & DeviceId) properties->deviceID = s.deviceId;
    if (s.fields & GpuType) properties->deviceType = VkPhysicalDeviceType(s.gpuType);
    if (s.fields & NumericDriverVersion) properties->driverVersion = s.driverNumber;
    properties->apiVersion = reportedVulkanVersion(properties->apiVersion);
}
void spoofChain(void *next) {
    const auto &s = settings();
    auto *node = static_cast<VkBaseOutStructure *>(next);
    for (unsigned depth = 0; node && depth < 32; ++depth, node = node->pNext) {
        char *name = nullptr, *info = nullptr;
        if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES) {
            auto *driver = reinterpret_cast<VkPhysicalDeviceDriverProperties *>(node);
            name = driver->driverName; info = driver->driverInfo;
        } else if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES) {
            auto *driver = reinterpret_cast<VkPhysicalDeviceVulkan12Properties *>(node);
            name = driver->driverName; info = driver->driverInfo;
        } else continue;
        if (s.fields & DriverName) {
            std::strncpy(name, s.driverName, VK_MAX_DRIVER_NAME_SIZE - 1);
            name[VK_MAX_DRIVER_NAME_SIZE - 1] = 0;
        }
        if (s.fields & DriverInfo) {
            std::strncpy(info, s.driverInfo, VK_MAX_DRIVER_INFO_SIZE - 1);
            info[VK_MAX_DRIVER_INFO_SIZE - 1] = 0;
        }
    }
}
void hook_vkGetPhysicalDeviceProperties(VkPhysicalDevice device, VkPhysicalDeviceProperties *properties) {
    auto original = orig_vkGetPhysicalDeviceProperties.get();
    if (!original) return;
    original(device, properties); spoofProperties(properties);
}
void hook_vkGetPhysicalDeviceProperties2(VkPhysicalDevice device, VkPhysicalDeviceProperties2 *properties) {
    auto original = orig_vkGetPhysicalDeviceProperties2.get();
    if (!original) original = orig_vkGetPhysicalDeviceProperties2KHR.get();
    if (!original) return;
    original(device, properties);
    if (properties) { spoofProperties(&properties->properties); spoofChain(properties->pNext); }
}
void hook_vkGetPhysicalDeviceProperties2KHR(VkPhysicalDevice device, VkPhysicalDeviceProperties2 *properties) {
    auto original = orig_vkGetPhysicalDeviceProperties2KHR.get();
    if (!original) original = orig_vkGetPhysicalDeviceProperties2.get();
    if (!original) return;
    original(device, properties);
    if (properties) { spoofProperties(&properties->properties); spoofChain(properties->pNext); }
}
VkResult hook_vkEnumerateInstanceVersion(uint32_t *version) {
    auto original = orig_vkEnumerateInstanceVersion.get();
    if (!original) return VK_ERROR_INITIALIZATION_FAILED;
    VkResult result = original(version);
    if (result == VK_SUCCESS && version) *version = reportedVulkanVersion(*version);
    return result;
}
}
void registerGpuNameHooks() {
    using namespace gpu_detail;
    const auto fields = settings().fields;
    if (fields & (GpuName | GpuVendor | GlesVersion | GlslVersion | DriverVersion)) {
        addHook(hook("libGLESv2.so", "glGetString", hook_glGetString, orig_glGetString));
        addHook(hook("libGLESv1_CM.so", "glGetString", hook_glGetString_v1, orig_glGetString_v1));
    }
    if (fields & GlesVersion)
        addHook(hook("libGLESv2.so", "glGetIntegerv", hook_glGetIntegerv, orig_glGetIntegerv));
    if (fields & (GpuVendor | EglVersion))
        addHook(hook("libEGL.so", "eglQueryString", hook_eglQueryString, orig_eglQueryString));
    if (fields & EglVersion)
        addHook(hook("libEGL.so", "eglInitialize", hook_eglInitialize, orig_eglInitialize));
    if (fields & (GpuName | GpuType | VendorId | DeviceId | VulkanVersion | NumericDriverVersion | DriverName | DriverInfo)) {
        addHook(hook("libvulkan.so", "vkGetPhysicalDeviceProperties", hook_vkGetPhysicalDeviceProperties, orig_vkGetPhysicalDeviceProperties));
        addHook(hook("libvulkan.so", "vkGetPhysicalDeviceProperties2", hook_vkGetPhysicalDeviceProperties2, orig_vkGetPhysicalDeviceProperties2));
        addHook(hook("libvulkan.so", "vkGetPhysicalDeviceProperties2KHR", hook_vkGetPhysicalDeviceProperties2KHR, orig_vkGetPhysicalDeviceProperties2KHR));
    }
    if (fields & VulkanVersion)
        addHook(hook("libvulkan.so", "vkEnumerateInstanceVersion", hook_vkEnumerateInstanceVersion, orig_vkEnumerateInstanceVersion));
}
}
