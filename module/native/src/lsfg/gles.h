#pragma once
#include <EGL/egl.h>
#include <cstdint>
namespace rtx::lsfg::gles {
void registerHooks();
void finishHooks();
void createdSurface(EGLDisplay display, EGLSurface surface);
bool present(EGLDisplay display, EGLSurface surface, decltype(&eglSwapBuffers) swap, EGLBoolean &result);
void observeNative(EGLDisplay display, EGLSurface surface, EGLBoolean result, uint64_t duration);
void retireSurface(EGLDisplay display, EGLSurface surface);
void retireContext(EGLDisplay display, EGLContext context);
void retireDisplay(EGLDisplay display);
bool wantsBufferAgeReset(EGLDisplay display, EGLSurface surface);
}
