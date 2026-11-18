#include "lod.h"
#include "config.h"
#include "hooks.h"
#include "log.h"
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <vulkan/vulkan.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace rtx {
namespace lod_detail {
Original<decltype(&glGetString)> queryString;
Original<decltype(&glTexParameteri)> texI;
Original<decltype(&glTexParameterf)> texF;
Original<decltype(&glSamplerParameteri)> samplerI;
Original<decltype(&glSamplerParameterf)> samplerF;
Original<PFN_vkCreateSampler> createSampler;
Original<PFN_vkCreateDevice> createDevice;
Original<PFN_vkDestroyDevice> destroyDevice;
Original<PFN_vkGetPhysicalDeviceProperties> properties;
std::mutex limitsMutex;
std::unordered_map<VkDevice, float> biasLimits;
std::atomic<unsigned long long> samplerCount{0};

bool gles3() {
    auto query = queryString.get();
    auto *value = query ? query(GL_VERSION) : nullptr;
    if (!value) return false;
    const char *version = reinterpret_cast<const char *>(value);
    return !strncmp(version, "OpenGL ES ", 10) && version[10] >= '3' && version[10] <= '9';
}
GLint filter(GLint value) {
    if (!config::bilinearMipmaps) return value;
    if (value == GL_LINEAR_MIPMAP_LINEAR) return GL_LINEAR_MIPMAP_NEAREST;
    if (value == GL_NEAREST_MIPMAP_LINEAR) return GL_NEAREST_MIPMAP_NEAREST;
    return value;
}
bool mipmapped(GLint value) {
    return value == GL_LINEAR_MIPMAP_LINEAR || value == GL_LINEAR_MIPMAP_NEAREST ||
           value == GL_NEAREST_MIPMAP_LINEAR || value == GL_NEAREST_MIPMAP_NEAREST;
}
bool ordinaryTarget(GLenum target) {
    return target == GL_TEXTURE_2D || target == GL_TEXTURE_3D ||
           target == GL_TEXTURE_2D_ARRAY || target == GL_TEXTURE_CUBE_MAP;
}
float parameter(GLenum name, float value, bool supportsLod) {
    if (!std::isfinite(value)) return value;
    if (name == GL_TEXTURE_MIN_FILTER) {
        if (value == GL_LINEAR_MIPMAP_LINEAR || value == GL_NEAREST_MIPMAP_LINEAR)
            return static_cast<float>(filter(static_cast<GLint>(value)));
    }
    if (name == GL_TEXTURE_MIN_LOD && supportsLod) return std::max(value, config::lodBias);
    if (name == GL_TEXTURE_MAX_ANISOTROPY_EXT && config::disableAnisotropy && value > 1) return 1;
    return value;
}
void textureI(GLenum target, GLenum name, GLint value) {
    auto original = texI.get();
    if (!original) return;
    if (name == GL_TEXTURE_MIN_LOD && ordinaryTarget(target) && gles3()) {
        if (auto floating = texF.get()) { floating(target, name, std::max(float(value), config::lodBias)); return; }
    }
    GLint changed = name == GL_TEXTURE_MIN_FILTER ? filter(value) : value;
    if (name == GL_TEXTURE_MAX_ANISOTROPY_EXT && config::disableAnisotropy && changed > 1) changed = 1;
    original(target, name, changed);
    if (name == GL_TEXTURE_MIN_FILTER && mipmapped(value) && ordinaryTarget(target) && gles3()) {
        if (auto floating = texF.get()) floating(target, GL_TEXTURE_MIN_LOD, config::lodBias);
    }
}
void textureF(GLenum target, GLenum name, GLfloat value) {
    auto original = texF.get();
    if (!original) return;
    bool supportsLod = (name == GL_TEXTURE_MIN_FILTER || name == GL_TEXTURE_MIN_LOD) && ordinaryTarget(target) && gles3();
    float changed = parameter(name, value, supportsLod);
    original(target, name, changed);
    if (name == GL_TEXTURE_MIN_FILTER && supportsLod &&
        (value == GL_LINEAR_MIPMAP_LINEAR || value == GL_LINEAR_MIPMAP_NEAREST ||
         value == GL_NEAREST_MIPMAP_LINEAR || value == GL_NEAREST_MIPMAP_NEAREST))
        original(target, GL_TEXTURE_MIN_LOD, config::lodBias);
}
void samplerInt(GLuint sampler, GLenum name, GLint value) {
    auto original = samplerI.get();
    if (!original) return;
    bool supportsLod = (name == GL_TEXTURE_MIN_FILTER || name == GL_TEXTURE_MIN_LOD) && gles3();
    if (name == GL_TEXTURE_MIN_LOD && supportsLod) {
        if (auto floating = samplerF.get()) { floating(sampler, name, std::max(float(value), config::lodBias)); return; }
    }
    GLint changed = name == GL_TEXTURE_MIN_FILTER ? filter(value) : value;
    if (name == GL_TEXTURE_MAX_ANISOTROPY_EXT && config::disableAnisotropy && changed > 1) changed = 1;
    original(sampler, name, changed);
    if (name == GL_TEXTURE_MIN_FILTER && mipmapped(value) && supportsLod)
        if (auto floating = samplerF.get()) floating(sampler, GL_TEXTURE_MIN_LOD, config::lodBias);
}
void samplerFloat(GLuint sampler, GLenum name, GLfloat value) {
    if (auto original = samplerF.get()) {
        bool supportsLod = (name == GL_TEXTURE_MIN_FILTER || name == GL_TEXTURE_MIN_LOD) && gles3();
        original(sampler, name, parameter(name, value, supportsLod));
        if (name == GL_TEXTURE_MIN_FILTER && supportsLod &&
            (value == GL_LINEAR_MIPMAP_LINEAR || value == GL_NEAREST_MIPMAP_LINEAR ||
             value == GL_LINEAR_MIPMAP_NEAREST || value == GL_NEAREST_MIPMAP_NEAREST))
            original(sampler, GL_TEXTURE_MIN_LOD, config::lodBias);
    }
}
VkResult deviceCreated(VkPhysicalDevice physical, const VkDeviceCreateInfo *info,
                       const VkAllocationCallbacks *allocator, VkDevice *device) {
    auto original = createDevice.get();
    if (!original) return VK_ERROR_INITIALIZATION_FAILED;
    VkResult result = original(physical, info, allocator, device);
    if (result == VK_SUCCESS && device && *device) {
        if (auto query = properties.get()) {
            VkPhysicalDeviceProperties props{};
            query(physical, &props);
            float limit = props.limits.maxSamplerLodBias;
            if (std::isfinite(limit) && limit >= 0) {
                std::lock_guard<std::mutex> lock(limitsMutex);
                biasLimits[*device] = limit;
            }
        }
    }
    return result;
}
void deviceDestroyed(VkDevice device, const VkAllocationCallbacks *allocator) {
    { std::lock_guard<std::mutex> lock(limitsMutex); biasLimits.erase(device); }
    if (auto original = destroyDevice.get()) original(device, allocator);
}
VkSamplerCreateInfo tuneSampler(const VkSamplerCreateInfo &info, float limit) {
    VkSamplerCreateInfo tuned = info;
    if (info.unnormalizedCoordinates || info.pNext || info.flags || !std::isfinite(info.minLod) ||
        !std::isfinite(info.maxLod) || !std::isfinite(info.mipLodBias) ||
        info.minLod > info.maxLod) return tuned;
    if (std::isfinite(limit) && limit >= 0)
        tuned.mipLodBias = std::clamp(info.mipLodBias + config::lodBias, -limit, limit);
    if (info.maxLod > 0.5f)
        tuned.minLod = std::min(info.maxLod, std::max(info.minLod, config::lodBias * 0.75f));
    if (config::bilinearMipmaps && info.mipmapMode == VK_SAMPLER_MIPMAP_MODE_LINEAR)
        tuned.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    if (config::disableAnisotropy && info.anisotropyEnable) {
        tuned.anisotropyEnable = VK_FALSE;
        tuned.maxAnisotropy = 1;
    }
    return tuned;
}
VkResult samplerCreated(VkDevice device, const VkSamplerCreateInfo *info,
                        const VkAllocationCallbacks *allocator, VkSampler *sampler) {
    auto original = createSampler.get();
    if (!original) return VK_ERROR_INITIALIZATION_FAILED;
    if (!info || info->sType != VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO || info->pNext || info->flags ||
        info->unnormalizedCoordinates) return original(device, info, allocator, sampler);
    float limit = -1;
    { std::lock_guard<std::mutex> lock(limitsMutex);
      auto found = biasLimits.find(device); if (found != biasLimits.end()) limit = found->second; }
    auto tuned = tuneSampler(*info, limit);
    VkResult result = original(device, &tuned, allocator, sampler);
    auto count = ++samplerCount;
    if (count <= 10 || count % 250 == 0)
        RTX_INFO("[VulkanLOD] sampler bias=%.2f minLod=%.2f result=%d", tuned.mipLodBias, tuned.minLod, result);
    return result;
}
}
void registerLodHooks() {
    using namespace lod_detail;
    if (!config::textureLod) return;
    queryString = reinterpret_cast<decltype(&glGetString)>(findSymbol("libGLESv2.so", "glGetString"));
    properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(findSymbol("libvulkan.so", "vkGetPhysicalDeviceProperties"));
    addHook(hook("libGLESv2.so", "glTexParameteri", textureI, texI));
    addHook(hook("libGLESv2.so", "glTexParameterf", textureF, texF));
    addHook(hook("libGLESv2.so", "glSamplerParameteri", samplerInt, samplerI));
    addHook(hook("libGLESv2.so", "glSamplerParameterf", samplerFloat, samplerF));
    addHook(hook("libvulkan.so", "vkCreateDevice", deviceCreated, createDevice));
    addHook(hook("libvulkan.so", "vkDestroyDevice", deviceDestroyed, destroyDevice));
    addHook(hook("libvulkan.so", "vkCreateSampler", samplerCreated, createSampler));
    RTX_INFO("[LOD] texture minimum LOD=%.2f, bilinear=%d, anisotropy off=%d",
             config::lodBias, config::bilinearMipmaps, config::disableAnisotropy);
}
}
