#pragma once
// The EGL display, GLES 3.1 context and pbuffer the GPU tests share, set up
// headless the way the presenter thread sets up its own (no window): the
// default display on Android, Mesa's surfaceless platform on a Linux host.
#include "gl_loader.h"
#include <cstdint>
#include <string>
#include <vector>

namespace fgtest {

class Env {
public:
    // Loads the driver and makes the context current. Runs once; later calls
    // return the first result.
    bool setup(std::string& error);
    bool ready() const { return state_ > 0; }
    const std::string& setupError() const { return error_; }

    // Files the EGL and GLES functions came from.
    std::string eglLibrary, glesLibrary;
    // True when both came from the system driver (/system, /vendor, /apex).
    bool systemDriver() const;

    EGLDisplay display = EGL_NO_DISPLAY;
    EGLConfig config = nullptr;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;
    int eglMajor = 0, eglMinor = 0;
    std::string renderer, version, vendor, glslVersion;
    bool highPriority = false;  // EGL_IMG_context_priority granted high, as the presenter asks

    bool hasGl(const char* extension) const;
    bool hasEgl(const char* extension) const;

    // Makes the pbuffer (the "window" Gpu::drawPhase draws into) at least
    // width x height. Keeps the context.
    bool ensureSurface(int width, int height);
    int surfaceWidth = 0, surfaceHeight = 0;

    // Reads width x height RGBA8 pixels of the pbuffer, bottom row first.
    std::vector<unsigned char> read(int width, int height);

    // Extension entry points (nullptr when absent).
    PFNEGLCREATEIMAGEKHRPROC createImage = nullptr;
    PFNEGLDESTROYIMAGEKHRPROC destroyImage = nullptr;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC imageTarget = nullptr;
    PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC nativeClientBuffer = nullptr;
    PFNGLGETQUERYOBJECTUI64VEXTPROC queryResult64 = nullptr;
    bool timerQueries = false;

    // Drains and counts pending GL errors (0 = none).
    int glErrors();

private:
    int state_ = 0;  // 0 not tried, 1 ready, -1 failed
    std::string error_;
    std::string glExtensions_, eglExtensions_;
};

// Peak resident memory of this process in KiB (VmRSS), 0 when unknown.
long residentKiB();

}  // namespace fgtest
