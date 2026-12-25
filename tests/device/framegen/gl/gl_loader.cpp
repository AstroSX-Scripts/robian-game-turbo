// Fills the pointers gl_loader.h routes EGL and GLES calls through.
#define FGTEST_GL_LOADER_IMPL 1
#include "gl_loader.h"
#include <cstdlib>
#include <dlfcn.h>
#include <vector>

namespace fgtest::gl {
#define FGTEST_EGL(name) decltype(&::name) name = nullptr;
#define FGTEST_GLES(name) decltype(&::name) name = nullptr;
#include "loader_functions.inc"
#undef FGTEST_EGL
#undef FGTEST_GLES

namespace {

// Candidates, best first. FGTEST_EGL_LIB / FGTEST_GLES_LIB override them.
std::vector<std::string> candidates(const char* variable, bool egl) {
    std::vector<std::string> list;
    if (const char* forced = std::getenv(variable); forced && *forced) {
        list.emplace_back(forced);
        return list;
    }
#ifdef __ANDROID__
    // The system driver by full path: Termux may have its own libEGL (Mesa)
    // earlier on the search path.
    const std::string dir = sizeof(void*) == 8 ? "/system/lib64/" : "/system/lib/";
    if (egl) {
        list = {dir + "libEGL.so", "libEGL.so"};
    } else {
        list = {dir + "libGLESv3.so", dir + "libGLESv2.so", "libGLESv3.so", "libGLESv2.so"};
    }
#else
    if (egl) {
        list = {"libEGL.so.1", "libEGL.so"};
    } else {
        list = {"libGLESv2.so.2", "libGLESv2.so"};
    }
#endif
    return list;
}

void* open(const std::vector<std::string>& list, std::string& opened, std::string& error) {
    for (const std::string& name : list) {
        if (void* handle = dlopen(name.c_str(), RTLD_NOW | RTLD_GLOBAL)) {
            opened = name;
            return handle;
        }
        const char* reason = dlerror();
        error += "  " + name + ": " + (reason ? reason : "not found") + "\n";
    }
    return nullptr;
}

std::string fileOf(void* symbol, const std::string& fallback) {
    Dl_info info{};
    if (symbol && dladdr(symbol, &info) && info.dli_fname) return info.dli_fname;
    return fallback;
}

}  // namespace

bool load(Libraries& libraries, std::string& error) {
    static int state = 0;  // 0 not tried, 1 loaded, -1 failed
    static Libraries loaded;
    static std::string failure;
    if (state != 0) {
        libraries = loaded;
        error = failure;
        return state > 0;
    }
    std::string tried;
    std::string eglName, glesName;
    void* egl = open(candidates("FGTEST_EGL_LIB", true), eglName, tried);
    void* gles = open(candidates("FGTEST_GLES_LIB", false), glesName, tried);
    if (!egl || !gles) {
        failure = std::string("cannot open the ") + (!egl ? "EGL" : "GLES") + " library:\n" + tried;
        error = failure;
        state = -1;
        return false;
    }
    eglGetProcAddress = reinterpret_cast<decltype(eglGetProcAddress)>(dlsym(egl, "eglGetProcAddress"));
    std::string missing;
#define FGTEST_EGL(name)                                                                  \
    if (!name) name = reinterpret_cast<decltype(name)>(dlsym(egl, #name));                \
    if (!name) missing += " " #name;
#define FGTEST_GLES(name)                                                                 \
    if (!name) name = reinterpret_cast<decltype(name)>(dlsym(gles, #name));               \
    if (!name && eglGetProcAddress)                                                       \
        name = reinterpret_cast<decltype(name)>(eglGetProcAddress(#name));                \
    if (!name) missing += " " #name;
#include "loader_functions.inc"
#undef FGTEST_EGL
#undef FGTEST_GLES
    loaded.egl = fileOf(reinterpret_cast<void*>(eglGetDisplay), eglName);
    loaded.gles = fileOf(reinterpret_cast<void*>(glDrawArrays), glesName);
    if (!missing.empty()) {
        failure = "functions missing from " + loaded.egl + " / " + loaded.gles + ":" + missing;
        error = failure;
        state = -1;
        return false;
    }
    libraries = loaded;
    state = 1;
    return true;
}

}  // namespace fgtest::gl
