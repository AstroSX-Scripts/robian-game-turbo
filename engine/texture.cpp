// Texture quality for virtual apps: mipmap LOD bias, texture filtering and
// anisotropic filtering, like a driver control panel. Only mipmapped textures
// and samplers change; render targets, video and our own passes do not.
//
// Vulkan takes the LOD bias as is (VkSamplerCreateInfo::mipLodBias). OpenGL ES
// has no LOD bias, so a positive bias becomes a minimum LOD (the most detailed
// levels are skipped) and a negative one is left out.
#include "texture.h"
#include "screen.h"
#include "hook.h"
#include "engine.h"
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <vulkan/vulkan.h>
#include <android/log.h>
#include <dlfcn.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

#define TEXTURE_LOG(level, ...) __android_log_print(level, "VirtualTexture", __VA_ARGS__)

namespace virtual_texture {
namespace {
enum Filtering { Quality = 0, Balanced = 1, Performance = 2 };

// Set once, before the guest's code runs.
float lodBias = 0.f;
int filtering = Quality;
int anisotropy = 0;  // 0 keeps the game's
std::atomic_bool active{false};

// The anisotropy to force: 1 turns it off, 0 keeps the game's.
int forcedAnisotropy() {
    if (anisotropy > 0) return anisotropy;
    return filtering == Performance ? 1 : 0;
}

// ---- OpenGL ES ----

// glTexParameter* and glSamplerParameter* share a shape: (target or sampler, pname, value).
using SetI = void (*)(GLuint, GLenum, GLint);
using SetF = void (*)(GLuint, GLenum, GLfloat);
using SetIv = void (*)(GLuint, GLenum, const GLint*);
using SetFv = void (*)(GLuint, GLenum, const GLfloat*);
using GetFv = void (*)(GLuint, GLenum, GLfloat*);

// Trampolines of libGLESv2 (2) and libGLESv3 (3), when it has its own copies.
SetI texI2 = nullptr, texI3 = nullptr, samplerI2 = nullptr, samplerI3 = nullptr;
SetF texF2 = nullptr, texF3 = nullptr, samplerF2 = nullptr, samplerF3 = nullptr;
SetIv texIv2 = nullptr, texIv3 = nullptr, samplerIv2 = nullptr, samplerIv3 = nullptr;
SetFv texFv2 = nullptr, texFv3 = nullptr, samplerFv2 = nullptr, samplerFv3 = nullptr;
// Unhooked calls for the parameters we add.
SetF rawTexF = nullptr, rawSamplerF = nullptr;
GetFv rawGetTexF = nullptr, rawGetSamplerF = nullptr;

struct Caps {
    EGLContext context = EGL_NO_CONTEXT;
    bool es3 = false, anisotropic = false;
    float maxAnisotropy = 1.f;
};
thread_local Caps caps;

// What the current context supports, nullptr without one.
const Caps* currentCaps() {
    EGLContext context = eglGetCurrentContext();
    if (context == EGL_NO_CONTEXT) return nullptr;
    if (caps.context != context) {
        caps = Caps{};
        caps.context = context;
        EGLint version = 0;
        eglQueryContext(eglGetCurrentDisplay(), context, EGL_CONTEXT_CLIENT_VERSION, &version);
        caps.es3 = version >= 3;
        auto* extensions = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
        caps.anisotropic = extensions && std::strstr(extensions, "GL_EXT_texture_filter_anisotropic");
        if (caps.anisotropic) {
            GLfloat maximum = 1.f;
            glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maximum);
            caps.maxAnisotropy = std::isfinite(maximum) && maximum >= 1.f ? maximum : 1.f;
        }
        TEXTURE_LOG(ANDROID_LOG_INFO, "GLES context %p es3=%d anisotropic=%d max=%.0f", context, int(caps.es3),
                    int(caps.anisotropic), caps.maxAnisotropy);
    }
    return &caps;
}

bool ordinaryTarget(GLenum target) {
    return target == GL_TEXTURE_2D || target == GL_TEXTURE_3D || target == GL_TEXTURE_2D_ARRAY ||
           target == GL_TEXTURE_CUBE_MAP || target == 0x9009 /* GL_TEXTURE_CUBE_MAP_ARRAY */;
}
bool mipmapped(GLint filter) {
    return filter == GL_LINEAR_MIPMAP_LINEAR || filter == GL_LINEAR_MIPMAP_NEAREST ||
           filter == GL_NEAREST_MIPMAP_LINEAR || filter == GL_NEAREST_MIPMAP_NEAREST;
}
// Balanced and Performance read one mipmap level instead of blending two.
GLint minificationFilter(GLint filter) {
    if (filtering == Quality) return filter;
    if (filter == GL_LINEAR_MIPMAP_LINEAR) return GL_LINEAR_MIPMAP_NEAREST;
    if (filter == GL_NEAREST_MIPMAP_LINEAR) return GL_NEAREST_MIPMAP_NEAREST;
    return filter;
}
template <bool Sampler>
void setFloat(GLuint object, GLenum name, GLfloat value) {
    if (auto set = Sampler ? rawSamplerF : rawTexF) set(object, name, value);
}
float clampedAnisotropy(int forced, const Caps& context) { return std::min(float(forced), context.maxAnisotropy); }

// After the game picks a mipmapped filter: the minimum LOD and the anisotropy.
template <bool Sampler>
void mipmapsChosen(GLuint object, const Caps& context) {
    if (lodBias > 0.f && context.es3) {
        GLfloat current = 0.f;
        if (auto get = Sampler ? rawGetSamplerF : rawGetTexF) get(object, GL_TEXTURE_MIN_LOD, &current);
        if (!(current >= lodBias)) setFloat<Sampler>(object, GL_TEXTURE_MIN_LOD, lodBias);
    }
    int forced = forcedAnisotropy();
    if (forced && context.anisotropic)
        setFloat<Sampler>(object, GL_TEXTURE_MAX_ANISOTROPY_EXT, clampedAnisotropy(forced, context));
}

// One parameter call; pass(value) makes the game's call with a value.
template <bool Sampler, typename T, typename Pass>
void apply(GLuint object, GLenum name, T value, Pass pass) {
    const Caps* context =
        active.load(std::memory_order_relaxed) && (Sampler || ordinaryTarget(object)) ? currentCaps() : nullptr;
    if (!context) {
        pass(value);
        return;
    }
    switch (name) {
        case GL_TEXTURE_MIN_FILTER: {
            GLint filter = GLint(value);
            pass(T(minificationFilter(filter)));
            if (mipmapped(filter)) mipmapsChosen<Sampler>(object, *context);
            return;
        }
        case GL_TEXTURE_MIN_LOD:
            if (lodBias > 0.f && context->es3 && !(float(value) >= lodBias)) {
                setFloat<Sampler>(object, name, lodBias);
                return;
            }
            break;
        case GL_TEXTURE_MAX_ANISOTROPY_EXT: {
            int forced = forcedAnisotropy();
            if (forced && context->anisotropic) {
                setFloat<Sampler>(object, name, clampedAnisotropy(forced, *context));
                return;
            }
            break;
        }
        default:
            break;
    }
    pass(value);
}
bool handled(GLenum name) {
    return name == GL_TEXTURE_MIN_FILTER || name == GL_TEXTURE_MIN_LOD || name == GL_TEXTURE_MAX_ANISOTROPY_EXT;
}

template <bool Sampler, SetI* Original>
void setI(GLuint object, GLenum name, GLint value) {
    apply<Sampler>(object, name, value, [&](GLint changed) { (*Original)(object, name, changed); });
}
template <bool Sampler, SetF* Original>
void setF(GLuint object, GLenum name, GLfloat value) {
    apply<Sampler>(object, name, value, [&](GLfloat changed) { (*Original)(object, name, changed); });
}
template <bool Sampler, SetIv* Original>
void setIv(GLuint object, GLenum name, const GLint* values) {
    if (!values || !handled(name)) {
        (*Original)(object, name, values);
        return;
    }
    apply<Sampler>(object, name, values[0], [&](GLint changed) { (*Original)(object, name, &changed); });
}
template <bool Sampler, SetFv* Original>
void setFv(GLuint object, GLenum name, const GLfloat* values) {
    if (!values || !handled(name)) {
        (*Original)(object, name, values);
        return;
    }
    apply<Sampler>(object, name, values[0], [&](GLfloat changed) { (*Original)(object, name, &changed); });
}

// ---- Vulkan ----

struct DeviceLimits {
    float maxBias = 2.f;  // the least a device may report
    float maxAnisotropy = 1.f;
    bool anisotropy = false;  // samplerAnisotropy is enabled
};
std::mutex devicesMutex;
std::unordered_map<VkDevice, DeviceLimits> devices;
PFN_vkCreateSampler createSamplerVk = nullptr;
PFN_vkGetPhysicalDeviceFeatures physicalFeatures = nullptr;
PFN_vkGetPhysicalDeviceProperties physicalProperties = nullptr;
std::atomic<unsigned> samplersLogged{0};

bool hasYcbcrConversion(const void* next) {
    auto* node = static_cast<const VkBaseInStructure*>(next);
    for (int depth = 0; node && depth < 32; ++depth, node = node->pNext)
        if (node->sType == VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO) return true;
    return false;
}

VkResult createdSampler(VkDevice device, const VkSamplerCreateInfo* info, const VkAllocationCallbacks* allocator,
                        VkSampler* out) {
    // Only mipmapped samplers of normalized coordinates, without YCbCr conversion.
    if (!active.load(std::memory_order_relaxed) || !info || info->sType != VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO ||
        info->unnormalizedCoordinates || !(info->maxLod > 0.f) || hasYcbcrConversion(info->pNext))
        return createSamplerVk(device, info, allocator, out);
    DeviceLimits limits;
    bool known = false;
    {
        std::lock_guard<std::mutex> lock(devicesMutex);
        auto found = devices.find(device);
        if (found != devices.end()) {
            limits = found->second;
            known = true;
        }
    }
    VkSamplerCreateInfo tuned = *info;
    if (lodBias != 0.f && std::isfinite(info->mipLodBias) && limits.maxBias > 0.f)
        tuned.mipLodBias = std::clamp(info->mipLodBias + lodBias, -limits.maxBias, limits.maxBias);
    if (filtering != Quality && tuned.mipmapMode == VK_SAMPLER_MIPMAP_MODE_LINEAR)
        tuned.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    int forced = forcedAnisotropy();
    if (forced == 1) {
        tuned.anisotropyEnable = VK_FALSE;
        tuned.maxAnisotropy = 1.f;
    } else if (forced > 1 && known && limits.anisotropy && !info->compareEnable &&
               info->minFilter == VK_FILTER_LINEAR && info->magFilter == VK_FILTER_LINEAR) {
        tuned.anisotropyEnable = VK_TRUE;
        tuned.maxAnisotropy = std::min(float(forced), std::max(1.f, limits.maxAnisotropy));
    }
    VkResult result = createSamplerVk(device, &tuned, allocator, out);
    if (result != VK_SUCCESS) result = createSamplerVk(device, info, allocator, out);
    unsigned count = ++samplersLogged;
    if (count <= 8 || count % 500 == 0)
        TEXTURE_LOG(ANDROID_LOG_INFO,
                    "Vulkan sampler #%u bias %.2f->%.2f mip %d->%d anisotropy %d/%.0f->%d/%.0f result=%d", count,
                    info->mipLodBias, tuned.mipLodBias, int(info->mipmapMode), int(tuned.mipmapMode),
                    int(info->anisotropyEnable), info->maxAnisotropy, int(tuned.anisotropyEnable), tuned.maxAnisotropy,
                    int(result));
    return result;
}

template <typename Function>
void hook(void* library, const char* name, void* replacement, Function& original, void* skipTarget = nullptr) {
    void* target = library ? dlsym(library, name) : nullptr;
    if (!target || target == skipTarget) return;
    int result = robian::engine::hookFunction(target, replacement, reinterpret_cast<void**>(&original));
    if (result) original = nullptr;
    TEXTURE_LOG(result ? ANDROID_LOG_WARN : ANDROID_LOG_INFO, "Hook %s target=%p result=%d", name, target, result);
}

void install() {
    static std::once_flag once;
    std::call_once(once, [] {
        initializeVirtualShortHooks();
        void* gl2 = dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL);
        void* gl3 = dlopen("libGLESv3.so", RTLD_NOW | RTLD_LOCAL);
        auto symbol = [&](const char* name) { return gl2 ? dlsym(gl2, name) : nullptr; };
        // Unhooked setters, taken from the trampolines below once they exist.
        rawGetTexF = reinterpret_cast<GetFv>(symbol("glGetTexParameterfv"));
        rawGetSamplerF = reinterpret_cast<GetFv>(symbol("glGetSamplerParameterfv"));
        void* texF = symbol("glTexParameterf");
        void* samplerF = symbol("glSamplerParameterf");
#define HOOK_GL(name, sampler, kind, original2, original3)                           \
    hook(gl2, name, reinterpret_cast<void*>(&kind<sampler, &original2>), original2); \
    hook(gl3, name, reinterpret_cast<void*>(&kind<sampler, &original3>), original3, symbol(name));
        HOOK_GL("glTexParameteri", false, setI, texI2, texI3)
        HOOK_GL("glTexParameterf", false, setF, texF2, texF3)
        HOOK_GL("glTexParameteriv", false, setIv, texIv2, texIv3)
        HOOK_GL("glTexParameterfv", false, setFv, texFv2, texFv3)
        HOOK_GL("glSamplerParameteri", true, setI, samplerI2, samplerI3)
        HOOK_GL("glSamplerParameterf", true, setF, samplerF2, samplerF3)
        HOOK_GL("glSamplerParameteriv", true, setIv, samplerIv2, samplerIv3)
        HOOK_GL("glSamplerParameterfv", true, setFv, samplerFv2, samplerFv3)
#undef HOOK_GL
        rawTexF = texF2 ? texF2 : reinterpret_cast<SetF>(texF);
        rawSamplerF = samplerF2 ? samplerF2 : reinterpret_cast<SetF>(samplerF);

        void* vulkan = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        if (vulkan) {
            physicalFeatures =
                reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures>(dlsym(vulkan, "vkGetPhysicalDeviceFeatures"));
            physicalProperties =
                reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(dlsym(vulkan, "vkGetPhysicalDeviceProperties"));
            hook(vulkan, "vkCreateSampler", reinterpret_cast<void*>(createdSampler), createSamplerVk);
        }
        active = true;
        TEXTURE_LOG(ANDROID_LOG_INFO, "Texture quality lodBias=%.1f filtering=%d anisotropy=%d", lodBias, filtering,
                    anisotropy);
    });
}
}  // namespace

VkResult createDevice(PFN_vkCreateDevice original, VkPhysicalDevice physical, const VkDeviceCreateInfo* info,
                      const VkAllocationCallbacks* allocator, VkDevice* out) {
    if (!active.load(std::memory_order_relaxed) || !info || !out || !physical)
        return original(physical, info, allocator, out);
    DeviceLimits limits;
    if (physicalProperties) {
        VkPhysicalDeviceProperties properties{};
        physicalProperties(physical, &properties);
        limits.maxBias = std::isfinite(properties.limits.maxSamplerLodBias) ? properties.limits.maxSamplerLodBias : 0.f;
        limits.maxAnisotropy =
            std::isfinite(properties.limits.maxSamplerAnisotropy) ? properties.limits.maxSamplerAnisotropy : 1.f;
    }
    VkPhysicalDeviceFeatures supported{};
    if (physicalFeatures) physicalFeatures(physical, &supported);
    // The game names its features in pEnabledFeatures or in a VkPhysicalDeviceFeatures2.
    const VkPhysicalDeviceFeatures2* chained = nullptr;
    auto* node = static_cast<const VkBaseInStructure*>(info->pNext);
    for (int depth = 0; node && depth < 32; ++depth, node = node->pNext)
        if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) {
            chained = reinterpret_cast<const VkPhysicalDeviceFeatures2*>(node);
            break;
        }
    const VkPhysicalDeviceFeatures* enabled = info->pEnabledFeatures ? info->pEnabledFeatures
                                              : chained              ? &chained->features
                                                                     : nullptr;
    limits.anisotropy = enabled && enabled->samplerAnisotropy;
    VkResult result = VK_ERROR_INITIALIZATION_FAILED;
    bool enabling = false;
    if (forcedAnisotropy() > 1 && supported.samplerAnisotropy && !limits.anisotropy) {
        VkDeviceCreateInfo copy = *info;
        VkPhysicalDeviceFeatures features{};
        VkPhysicalDeviceFeatures2 features2{};
        if (!chained) {
            if (info->pEnabledFeatures) features = *info->pEnabledFeatures;
            features.samplerAnisotropy = VK_TRUE;
            copy.pEnabledFeatures = &features;
            enabling = true;
        } else if (info->pNext == chained) {
            // Replaced in place at the head of the chain; deeper ones are the game's to keep.
            features2 = *chained;
            features2.features.samplerAnisotropy = VK_TRUE;
            copy.pNext = &features2;
            enabling = true;
        }
        if (enabling) {
            result = original(physical, &copy, allocator, out);
            if (result != VK_SUCCESS) enabling = false;
        }
        TEXTURE_LOG(ANDROID_LOG_INFO, "vkCreateDevice: samplerAnisotropy enabled=%d result=%d", int(enabling),
                    int(result));
    }
    if (!enabling)
        result = original(physical, info, allocator, out);
    else
        limits.anisotropy = true;
    if (result == VK_SUCCESS && *out) {
        std::lock_guard<std::mutex> lock(devicesMutex);
        devices[*out] = limits;
    }
    return result;
}

void deviceDestroyed(VkDevice device) {
    std::lock_guard<std::mutex> lock(devicesMutex);
    devices.erase(device);
}

void* route(const char* name, void* resolved) {
    if (!active.load(std::memory_order_relaxed) || !name || !resolved) return nullptr;
#define ROUTE(symbol, original, replacement)                                      \
    if (std::strcmp(name, symbol) == 0) {                                         \
        if (!original) original = reinterpret_cast<decltype(original)>(resolved); \
        return reinterpret_cast<void*>(replacement);                              \
    }
    ROUTE("glTexParameteri", texI2, (&setI<false, &texI2>))
    ROUTE("glTexParameterf", texF2, (&setF<false, &texF2>))
    ROUTE("glTexParameteriv", texIv2, (&setIv<false, &texIv2>))
    ROUTE("glTexParameterfv", texFv2, (&setFv<false, &texFv2>))
    ROUTE("glSamplerParameteri", samplerI2, (&setI<true, &samplerI2>))
    ROUTE("glSamplerParameterf", samplerF2, (&setF<true, &samplerF2>))
    ROUTE("glSamplerParameteriv", samplerIv2, (&setIv<true, &samplerIv2>))
    ROUTE("glSamplerParameterfv", samplerFv2, (&setFv<true, &samplerFv2>))
    ROUTE("vkCreateSampler", createSamplerVk, createdSampler)
#undef ROUTE
    return nullptr;
}
}  // namespace virtual_texture

void robian::engine::setTextureSettings(float bias, int filter, int maxAnisotropy) {
    using namespace virtual_texture;
    lodBias = std::isfinite(bias) && std::fabs(bias) <= 4.f ? bias : 0.f;
    filtering = filter >= Quality && filter <= Performance ? int(filter) : int(Quality);
    anisotropy =
        maxAnisotropy == 1 || maxAnisotropy == 2 || maxAnisotropy == 4 || maxAnisotropy == 8 || maxAnisotropy == 16
            ? int(maxAnisotropy)
            : 0;
    if (lodBias == 0.f && filtering == Quality && anisotropy == 0) return;
    install();
}
