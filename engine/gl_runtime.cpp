#include "target.h"
#include "engine.h"

#if ENGINE_RUNTIME_GL
// Resolves the pointers gl_runtime.h routes EGL/GLES/libandroid calls through. Compiled
// with ENGINE_GL_RUNTIME_IMPL, so the names below are the real functions.
#include "gl_runtime.h"
#include <android/log.h>
#include <dlfcn.h>
#include <cstring>

namespace robian::gl {
#define ENGINE_GL_FUNCTION(name) decltype(&::name) name = nullptr;
#include "gl_functions.inc"
#undef ENGINE_GL_FUNCTION
#define ENGINE_ANDROID_FUNCTION(name) decltype(&::name) name = nullptr;
#include "android_functions.inc"
#undef ENGINE_ANDROID_FUNCTION
}  // namespace robian::gl

namespace robian::engine {
bool loadGraphicsLibraries() {
    static int state = 0;  // 0 not tried, 1 ready, -1 failed
    if (state) return state > 0;
    void* egl = dlopen("libEGL.so", RTLD_NOW);
    void* gles = dlopen("libGLESv3.so", RTLD_NOW);
    if (!gles) gles = dlopen("libGLESv2.so", RTLD_NOW);
    void* android = dlopen("libandroid.so", RTLD_NOW);
    if (!egl || !gles || !android) {
        __android_log_print(ANDROID_LOG_ERROR, "VirtualRender",
                            "Graphics libraries unavailable: EGL=%p GLES=%p android=%p (%s)", egl, gles, android,
                            dlerror());
        state = -1;
        return false;
    }
    auto resolve = [&](const char* name) -> void* {
        void* symbol = dlsym(std::strncmp(name, "egl", 3) == 0 ? egl : gles, name);
        // Never ::eglGetProcAddress here: that would link libEGL back in.
        if (!symbol && gl::eglGetProcAddress) symbol = reinterpret_cast<void*>(gl::eglGetProcAddress(name));
        return symbol;
    };
    // eglGetProcAddress is needed by resolve() itself.
    gl::eglGetProcAddress = reinterpret_cast<decltype(gl::eglGetProcAddress)>(dlsym(egl, "eglGetProcAddress"));
    bool essential = gl::eglGetProcAddress != nullptr;
    int missing = 0;
#define ENGINE_GL_FUNCTION(name)                                                                     \
    if (!gl::name) gl::name = reinterpret_cast<decltype(gl::name)>(resolve(#name));                  \
    if (!gl::name) {                                                                                 \
        ++missing;                                                                                   \
        __android_log_print(ANDROID_LOG_WARN, "VirtualRender", "GL function %s unavailable", #name); \
        if (std::strncmp(#name, "egl", 3) == 0) essential = false;                                   \
    }
#include "gl_functions.inc"
#undef ENGINE_GL_FUNCTION
#define ENGINE_ANDROID_FUNCTION(name)                                                                        \
    gl::name = reinterpret_cast<decltype(gl::name)>(dlsym(android, #name));                                  \
    if (!gl::name) {                                                                                         \
        ++missing;                                                                                           \
        essential = false;                                                                                   \
        __android_log_print(ANDROID_LOG_WARN, "VirtualRender", "libandroid function %s unavailable", #name); \
    }
#include "android_functions.inc"
#undef ENGINE_ANDROID_FUNCTION
    state = essential ? 1 : -1;
    __android_log_print(essential ? ANDROID_LOG_INFO : ANDROID_LOG_ERROR, "VirtualRender",
                        "Graphics libraries %s (%d functions missing)", essential ? "loaded" : "incomplete", missing);
    return state > 0;
}
}  // namespace robian::engine
#else
namespace robian::engine {
bool loadGraphicsLibraries() { return true; }  // linked directly against libEGL/libGLESv3
}  // namespace robian::engine
#endif
