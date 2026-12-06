#pragma once
#include <EGL/egl.h>

// MSAA limit for virtual OpenGL ES apps (VIRTUAL_MSAA), read once at launch:
// multisampled windows and framebuffers get at most that many samples.
namespace virtual_msaa {
// The config to create a context or surface with in place of |config|: the
// same but for fewer samples, when the limit asks for it and one exists.
EGLConfig config(EGLDisplay display, EGLConfig config);
// Our replacement for an EGL or GL entry point resolved by name, else nullptr.
void* route(const char* name, void* resolved);
}
