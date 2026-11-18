#pragma once
#include "common.h"
#include <EGL/egl.h>
namespace rtx::lsfg::gles { struct State; }
namespace rtx::display {
EGLBoolean swapGles(lsfg::gles::State &state, decltype(&eglSwapBuffers) original, Kind kind);
void pollGles(lsfg::gles::State &state);
}
