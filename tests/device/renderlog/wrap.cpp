// Puts RenderLog's wrappers in front of the driver functions gl_loader.cpp
// loaded: the same route() games' eglGetProcAddress lookups go through, so
// no hooking library is needed in Termux.
#define FGTEST_GL_LOADER_IMPL 1
#include "gl_loader.h"
#include "blackhole_scene.h"
#include "renderlog/renderlog.h"
#include <type_traits>

namespace renderlog_test {
Uniform1f directUniform1f = nullptr;

int routeLoader() {
    directUniform1f = reinterpret_cast<Uniform1f>(fgtest::gl::glUniform1f);
    int wrapped = 0;
    auto wrap = [&](const char* name, auto& pointer) {
        void* before = reinterpret_cast<void*>(pointer);
        void* after = robian::render_log::route(name, before);
        if (after == before) return;
        pointer = reinterpret_cast<std::remove_reference_t<decltype(pointer)>>(after);
        ++wrapped;
    };
#define FGTEST_EGL(name) wrap(#name, fgtest::gl::name);
#define FGTEST_GLES(name) wrap(#name, fgtest::gl::name);
#include "loader_functions.inc"
#undef FGTEST_EGL
#undef FGTEST_GLES
    return wrapped;
}
}  // namespace renderlog_test
