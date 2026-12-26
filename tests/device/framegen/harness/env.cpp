#include "env.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fgtest {
namespace {

bool listed(const std::string& list, const char* name) {
    const size_t length = std::strlen(name);
    for (size_t at = list.find(name); at != std::string::npos; at = list.find(name, at + length)) {
        const bool start = at == 0 || list[at - 1] == ' ';
        const bool end = at + length == list.size() || list[at + length] == ' ';
        if (start && end) return true;
    }
    return false;
}

std::string hex(unsigned value) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "0x%x", value);
    return buffer;
}

std::string text(const GLubyte* value) { return value ? reinterpret_cast<const char*>(value) : ""; }

bool systemPath(const std::string& path) {
    return path.rfind("/system/", 0) == 0 || path.rfind("/vendor/", 0) == 0 || path.rfind("/apex/", 0) == 0 ||
           path.rfind("/odm/", 0) == 0;
}

}  // namespace

bool Env::systemDriver() const { return systemPath(eglLibrary) && systemPath(glesLibrary); }
bool Env::hasGl(const char* extension) const { return listed(glExtensions_, extension); }
bool Env::hasEgl(const char* extension) const { return listed(eglExtensions_, extension); }

bool Env::setup(std::string& error) {
    if (state_ != 0) {
        error = error_;
        return state_ > 0;
    }
    state_ = -1;
    auto failed = [&](const std::string& why) {
        error_ = why;
        error = why;
        return false;
    };
    gl::Libraries libraries;
    std::string why;
    if (!gl::load(libraries, why)) return failed(why);
    eglLibrary = libraries.egl;
    glesLibrary = libraries.gles;

#ifdef __ANDROID__
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
#else
    // Headless on the host: Mesa's surfaceless platform needs no X or Wayland.
    const char* clientExtensions = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    auto platformDisplay =
        reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
    if (platformDisplay && clientExtensions && listed(clientExtensions, "EGL_MESA_platform_surfaceless"))
        display = platformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
    if (display == EGL_NO_DISPLAY) display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
#endif
    if (display == EGL_NO_DISPLAY) return failed("eglGetDisplay returned no display");
    if (!eglInitialize(display, &eglMajor, &eglMinor))
        return failed("eglInitialize failed (EGL error " + hex(unsigned(eglGetError())) + ")");
    eglExtensions_ = eglQueryString(display, EGL_EXTENSIONS) ? eglQueryString(display, EGL_EXTENSIONS) : "";
    if (!eglBindAPI(EGL_OPENGL_ES_API)) return failed("eglBindAPI(EGL_OPENGL_ES_API) failed");

    const EGLint configAttributes[] = {EGL_SURFACE_TYPE,
                                       EGL_PBUFFER_BIT,
                                       EGL_RENDERABLE_TYPE,
                                       EGL_OPENGL_ES3_BIT_KHR,
                                       EGL_RED_SIZE,
                                       8,
                                       EGL_GREEN_SIZE,
                                       8,
                                       EGL_BLUE_SIZE,
                                       8,
                                       EGL_ALPHA_SIZE,
                                       8,
                                       EGL_NONE};
    EGLint count = 0;
    if (!eglChooseConfig(display, configAttributes, &config, 1, &count) || count < 1)
        return failed("no RGBA8 pbuffer config with GLES 3");

    // The presenter asks for a high-priority context; so do the tests, so the
    // timings match what the presenter gets.
    const bool priority = hasEgl("EGL_IMG_context_priority");
    const EGLint withPriority[] = {
        EGL_CONTEXT_MAJOR_VERSION_KHR, 3,       EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_CONTEXT_PRIORITY_LEVEL_IMG,
        EGL_CONTEXT_PRIORITY_HIGH_IMG, EGL_NONE};
    const EGLint plain[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 1, EGL_NONE};
    if (priority) context = eglCreateContext(display, config, EGL_NO_CONTEXT, withPriority);
    if (context == EGL_NO_CONTEXT) context = eglCreateContext(display, config, EGL_NO_CONTEXT, plain);
    if (context == EGL_NO_CONTEXT)
        return failed("no GLES 3.1 context (EGL error " + hex(unsigned(eglGetError())) + ")");
    if (priority) {
        EGLint granted = 0;
        eglQueryContext(display, context, EGL_CONTEXT_PRIORITY_LEVEL_IMG, &granted);
        highPriority = granted == EGL_CONTEXT_PRIORITY_HIGH_IMG;
    }
    if (!ensureSurface(64, 64)) return failed("cannot create or bind a pbuffer");

    renderer = text(glGetString(GL_RENDERER));
    version = text(glGetString(GL_VERSION));
    vendor = text(glGetString(GL_VENDOR));
    glslVersion = text(glGetString(GL_SHADING_LANGUAGE_VERSION));
    glExtensions_ = text(glGetString(GL_EXTENSIONS));

    createImage = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
    destroyImage = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
    imageTarget =
        reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(eglGetProcAddress("glEGLImageTargetTexture2DOES"));
    if (hasEgl("EGL_ANDROID_get_native_client_buffer"))
        nativeClientBuffer = reinterpret_cast<PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC>(
            eglGetProcAddress("eglGetNativeClientBufferANDROID"));
    if (hasGl("GL_EXT_disjoint_timer_query"))
        queryResult64 =
            reinterpret_cast<PFNGLGETQUERYOBJECTUI64VEXTPROC>(eglGetProcAddress("glGetQueryObjectui64vEXT"));
    timerQueries = queryResult64 != nullptr;
    glErrors();
    state_ = 1;
    error_.clear();
    return true;
}

bool Env::ensureSurface(int width, int height) {
    if (surface != EGL_NO_SURFACE && width <= surfaceWidth && height <= surfaceHeight) return true;
    const int w = std::max(width, surfaceWidth), h = std::max(height, surfaceHeight);
    const EGLint attributes[] = {EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE};
    EGLSurface next = eglCreatePbufferSurface(display, config, attributes);
    if (next == EGL_NO_SURFACE) return false;
    if (!eglMakeCurrent(display, next, next, context)) {
        eglDestroySurface(display, next);
        return false;
    }
    if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
    surface = next;
    surfaceWidth = w;
    surfaceHeight = h;
    return true;
}

std::vector<unsigned char> Env::read(int width, int height) {
    std::vector<unsigned char> pixels(size_t(width) * size_t(height) * 4);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    return pixels;
}

int Env::glErrors() {
    int count = 0;
    while (count < 64 && glGetError() != GL_NO_ERROR) ++count;
    return count;
}

long residentKiB() {
    FILE* status = std::fopen("/proc/self/status", "r");
    if (!status) return 0;
    char line[256];
    long value = 0;
    while (std::fgets(line, sizeof(line), status)) {
        if (std::strncmp(line, "VmRSS:", 6) == 0) {
            value = std::strtol(line + 6, nullptr, 10);
            break;
        }
    }
    std::fclose(status);
    return value;
}

}  // namespace fgtest
