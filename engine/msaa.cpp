// MSAA limit for virtual OpenGL ES apps, like a driver control panel's
// (Vulkan: msaa_vulkan.cpp).
// Only lowers what the game asks for: a game without MSAA stays without it.
//
// The window's samples come from its EGL config. The game keeps choosing
// configs as it likes; its context and surfaces are then created with an
// otherwise identical config of fewer samples. Offscreen framebuffers are
// capped where their storage is made.
#include "msaa.h"
#include "screen.h"
#include "hook.h"
#include "engine.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <android/log.h>
#include <dlfcn.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

#define MSAA_LOG(level, ...) __android_log_print(level, "VirtualMsaa", __VA_ARGS__)

namespace virtual_msaa {
namespace {
// Set once, before the guest's code runs: the most samples allowed, 0 for no
// limit; 1 means none (single-sampled).
int maxSamples = 0;
std::atomic_bool active{false};
std::atomic<unsigned> capsLogged{0};

// The samples a request of |samples| gets.
GLsizei limited(GLsizei samples) {
    GLsizei most = maxSamples <= 1 ? 0 : maxSamples;
    return samples > most ? most : samples;
}
void logCap(const char* call, GLsizei from, GLsizei to) {
    if (from == to) return;
    unsigned count = ++capsLogged;
    if (count <= 12 || count % 200 == 0) MSAA_LOG(ANDROID_LOG_INFO, "%s samples %d -> %d (#%u)", call, from, to, count);
}

// ---- EGL configs ----

using GetConfigs = EGLBoolean (*)(EGLDisplay, EGLConfig*, EGLint, EGLint*);
using GetConfigAttrib = EGLBoolean (*)(EGLDisplay, EGLConfig, EGLint, EGLint*);
using GetError = EGLint (*)();
GetConfigs getConfigs = nullptr;
GetConfigAttrib getConfigAttrib = nullptr;
GetError getError = nullptr;
std::mutex configsMutex;
std::map<std::pair<EGLDisplay, EGLConfig>, EGLConfig> replacements;

// Attributes a replacement must share. An attribute the driver does not know reads as 0.
constexpr EGLint sameAttributes[] = {
    EGL_COLOR_BUFFER_TYPE,
    EGL_RED_SIZE,
    EGL_GREEN_SIZE,
    EGL_BLUE_SIZE,
    EGL_ALPHA_SIZE,
    EGL_LUMINANCE_SIZE,
    EGL_DEPTH_SIZE,
    EGL_STENCIL_SIZE,
    EGL_NATIVE_VISUAL_ID,
    EGL_CONFORMANT,
    0x3142 /* EGL_RECORDABLE_ANDROID */,
    0x3147 /* EGL_FRAMEBUFFER_TARGET_ANDROID */,
    0x3339 /* EGL_COLOR_COMPONENT_TYPE_EXT */,
};
EGLint attribute(EGLDisplay display, EGLConfig config, EGLint name) {
    EGLint value = 0;
    if (!getConfigAttrib(display, config, name, &value)) {
        value = 0;
        if (getError) getError();  // an unknown attribute; leave no error behind
    }
    return value;
}
bool covers(EGLint have, EGLint need) { return (have & need) == need; }

EGLConfig findReplacement(EGLDisplay display, EGLConfig config) {
    EGLint samples = attribute(display, config, EGL_SAMPLES);
    EGLint target = limited(samples);
    if (samples <= target) return config;
    EGLint count = 0;
    if (!getConfigs(display, nullptr, 0, &count) || count <= 0) return config;
    std::vector<EGLConfig> configs(static_cast<size_t>(count));
    if (!getConfigs(display, configs.data(), count, &count)) return config;
    configs.resize(size_t(std::max<EGLint>(count, 0)));
    EGLint surfaceType = attribute(display, config, EGL_SURFACE_TYPE);
    EGLint renderableType = attribute(display, config, EGL_RENDERABLE_TYPE);
    EGLConfig best = config;
    EGLint bestSamples = -1;
    for (EGLConfig candidate : configs) {
        EGLint candidateSamples = attribute(display, candidate, EGL_SAMPLES);
        if (candidateSamples > target || candidateSamples <= bestSamples) continue;
        if (!covers(attribute(display, candidate, EGL_SURFACE_TYPE), surfaceType) ||
            !covers(attribute(display, candidate, EGL_RENDERABLE_TYPE), renderableType))
            continue;
        bool same = true;
        for (EGLint name : sameAttributes)
            if (attribute(display, candidate, name) != attribute(display, config, name)) {
                same = false;
                break;
            }
        if (!same) continue;
        best = candidate;
        bestSamples = candidateSamples;
    }
    MSAA_LOG(ANDROID_LOG_INFO, "EGL config %p samples=%d -> %p samples=%d", config, samples, best,
             best == config ? samples : bestSamples);
    return best;
}

// ---- Hooks ----

using CreateContext = EGLContext (*)(EGLDisplay, EGLConfig, EGLContext, const EGLint*);
using CreatePbuffer = EGLSurface (*)(EGLDisplay, EGLConfig, const EGLint*);
using RenderbufferStorage = void (*)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
using FramebufferTexture = void (*)(GLenum, GLenum, GLenum, GLuint, GLint, GLsizei);
using TexStorage2D = void (*)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLboolean);
using TexStorage3D = void (*)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei, GLboolean);

CreateContext createContext = nullptr;
CreatePbuffer createPbuffer = nullptr;
// libGLESv2 (2), libGLESv3 (3) when it has its own copy, and extension variants.
RenderbufferStorage storage2 = nullptr, storage3 = nullptr, storageExt = nullptr, storageImg = nullptr;
FramebufferTexture textureExt = nullptr, textureImg = nullptr;
TexStorage2D texStorage2 = nullptr, texStorage3 = nullptr;
TexStorage3D texStorage3D2 = nullptr, texStorage3D3 = nullptr, texStorage3DOes = nullptr;

EGLContext createdContext(EGLDisplay display, EGLConfig chosen, EGLContext share, const EGLint* attributes) {
    return createContext(display, config(display, chosen), share, attributes);
}
EGLSurface createdPbuffer(EGLDisplay display, EGLConfig chosen, const EGLint* attributes) {
    return createPbuffer(display, config(display, chosen), attributes);
}
template <RenderbufferStorage* Original>
void renderbufferStorage(GLenum target, GLsizei samples, GLenum format, GLsizei width, GLsizei height) {
    GLsizei changed = active.load(std::memory_order_relaxed) ? limited(samples) : samples;
    logCap("RenderbufferStorageMultisample", samples, changed);
    (*Original)(target, changed, format, width, height);
}
template <FramebufferTexture* Original>
void framebufferTexture(GLenum target, GLenum attachment, GLenum textureTarget, GLuint texture, GLint level,
                        GLsizei samples) {
    GLsizei changed = active.load(std::memory_order_relaxed) ? limited(samples) : samples;
    logCap("FramebufferTexture2DMultisample", samples, changed);
    (*Original)(target, attachment, textureTarget, texture, level, changed);
}
// Multisample textures keep at least one sample: their target and shaders stay valid.
template <TexStorage2D* Original>
void texStorage2D(GLenum target, GLsizei samples, GLenum format, GLsizei width, GLsizei height, GLboolean fixed) {
    GLsizei changed =
        active.load(std::memory_order_relaxed) && samples > 0 ? std::max<GLsizei>(limited(samples), 1) : samples;
    logCap("TexStorage2DMultisample", samples, changed);
    (*Original)(target, changed, format, width, height, fixed);
}
template <TexStorage3D* Original>
void texStorage3D(GLenum target, GLsizei samples, GLenum format, GLsizei width, GLsizei height, GLsizei depth,
                  GLboolean fixed) {
    GLsizei changed =
        active.load(std::memory_order_relaxed) && samples > 0 ? std::max<GLsizei>(limited(samples), 1) : samples;
    logCap("TexStorage3DMultisample", samples, changed);
    (*Original)(target, changed, format, width, height, depth, fixed);
}

template <typename Function>
void hook(void* library, const char* name, void* replacement, Function& original, void* skipTarget = nullptr) {
    void* target = library ? dlsym(library, name) : nullptr;
    if (!target || target == skipTarget) return;
    int result = robian::engine::hookFunction(target, replacement, reinterpret_cast<void**>(&original));
    if (result) original = nullptr;
    MSAA_LOG(result ? ANDROID_LOG_WARN : ANDROID_LOG_INFO, "Hook %s target=%p result=%d", name, target, result);
}

void install() {
    static std::once_flag once;
    std::call_once(once, [] {
        initializeVirtualShortHooks();
        void* egl = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
        if (egl) {
            getConfigs = reinterpret_cast<GetConfigs>(dlsym(egl, "eglGetConfigs"));
            getConfigAttrib = reinterpret_cast<GetConfigAttrib>(dlsym(egl, "eglGetConfigAttrib"));
            getError = reinterpret_cast<GetError>(dlsym(egl, "eglGetError"));
            hook(egl, "eglCreateContext", reinterpret_cast<void*>(createdContext), createContext);
            hook(egl, "eglCreatePbufferSurface", reinterpret_cast<void*>(createdPbuffer), createPbuffer);
        }
        void* gl2 = dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL);
        void* gl3 = dlopen("libGLESv3.so", RTLD_NOW | RTLD_LOCAL);
        auto symbol = [&](const char* name) { return gl2 ? dlsym(gl2, name) : nullptr; };
#define HOOK_GL(library, name, kind, original, skip) \
    hook(library, name, reinterpret_cast<void*>(&kind<&original>), original, skip);
        HOOK_GL(gl2, "glRenderbufferStorageMultisample", renderbufferStorage, storage2, nullptr)
        HOOK_GL(gl3, "glRenderbufferStorageMultisample", renderbufferStorage, storage3,
                symbol("glRenderbufferStorageMultisample"))
        HOOK_GL(gl2, "glRenderbufferStorageMultisampleEXT", renderbufferStorage, storageExt, nullptr)
        HOOK_GL(gl2, "glRenderbufferStorageMultisampleIMG", renderbufferStorage, storageImg, nullptr)
        HOOK_GL(gl2, "glFramebufferTexture2DMultisampleEXT", framebufferTexture, textureExt, nullptr)
        HOOK_GL(gl2, "glFramebufferTexture2DMultisampleIMG", framebufferTexture, textureImg, nullptr)
        HOOK_GL(gl2, "glTexStorage2DMultisample", texStorage2D, texStorage2, nullptr)
        HOOK_GL(gl3, "glTexStorage2DMultisample", texStorage2D, texStorage3, symbol("glTexStorage2DMultisample"))
        HOOK_GL(gl2, "glTexStorage3DMultisample", texStorage3D, texStorage3D2, nullptr)
        HOOK_GL(gl3, "glTexStorage3DMultisample", texStorage3D, texStorage3D3, symbol("glTexStorage3DMultisample"))
        HOOK_GL(gl2, "glTexStorage3DMultisampleOES", texStorage3D, texStorage3DOes, nullptr)
#undef HOOK_GL
        active = true;
        installVulkan();
        MSAA_LOG(ANDROID_LOG_INFO, "MSAA limit %d samples", maxSamples);
    });
}
}  // namespace

EGLConfig config(EGLDisplay display, EGLConfig chosen) {
    if (!active.load(std::memory_order_relaxed) || !createContext || !getConfigs || !getConfigAttrib ||
        display == EGL_NO_DISPLAY || !chosen)
        return chosen;
    std::lock_guard<std::mutex> lock(configsMutex);
    auto key = std::make_pair(display, chosen);
    auto found = replacements.find(key);
    if (found != replacements.end()) return found->second;
    EGLConfig replacement = findReplacement(display, chosen);
    replacements[key] = replacement;
    return replacement;
}

int limit() { return active.load(std::memory_order_relaxed) ? maxSamples : 0; }

void* route(const char* name, void* resolved) {
    if (!active.load(std::memory_order_relaxed) || !name || !resolved) return nullptr;
    if (void* vulkan = routeVulkan(name, resolved)) return vulkan;
#define ROUTE(symbol, original, replacement)                                      \
    if (std::strcmp(name, symbol) == 0) {                                         \
        if (!original) original = reinterpret_cast<decltype(original)>(resolved); \
        return reinterpret_cast<void*>(replacement);                              \
    }
    ROUTE("eglCreateContext", createContext, createdContext)
    ROUTE("eglCreatePbufferSurface", createPbuffer, createdPbuffer)
    ROUTE("glRenderbufferStorageMultisample", storage2, (&renderbufferStorage<&storage2>))
    ROUTE("glRenderbufferStorageMultisampleEXT", storageExt, (&renderbufferStorage<&storageExt>))
    ROUTE("glRenderbufferStorageMultisampleIMG", storageImg, (&renderbufferStorage<&storageImg>))
    ROUTE("glFramebufferTexture2DMultisampleEXT", textureExt, (&framebufferTexture<&textureExt>))
    ROUTE("glFramebufferTexture2DMultisampleIMG", textureImg, (&framebufferTexture<&textureImg>))
    ROUTE("glTexStorage2DMultisample", texStorage2, (&texStorage2D<&texStorage2>))
    ROUTE("glTexStorage3DMultisample", texStorage3D2, (&texStorage3D<&texStorage3D2>))
    ROUTE("glTexStorage3DMultisampleOES", texStorage3DOes, (&texStorage3D<&texStorage3DOes>))
#undef ROUTE
    return nullptr;
}
}  // namespace virtual_msaa

void robian::engine::setMsaa(int samples) {
    using namespace virtual_msaa;
    maxSamples = samples == 1 || samples == 2 || samples == 4 ? int(samples) : 0;
    if (maxSamples) install();
}
