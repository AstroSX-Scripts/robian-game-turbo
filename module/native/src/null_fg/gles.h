#pragma once
#include <EGL/egl.h>
namespace rtx::lsfg::gles { struct State; }
namespace rtx::nullfg {
struct Gles;
bool initializeGles(lsfg::gles::State &state);
bool presentGles(lsfg::gles::State &state, decltype(&eglSwapBuffers) swap, EGLBoolean &result);
void releaseGles(lsfg::gles::State &state, bool bound);
}
