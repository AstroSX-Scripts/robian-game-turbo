#include "errors.h"
#include "../../hooks.h"
#include "../../log.h"
#include <deque>
#include <map>
#include <mutex>
#include <atomic>

namespace rtx::lsfg::gles {
namespace {
Original<decltype(&glGetError)> glError;
Original<decltype(&eglGetError)> eglError;
std::atomic<bool> installed{false};
thread_local EGLint pendingEgl = EGL_SUCCESS;
std::mutex mutex;
std::map<EGLContext, std::deque<GLenum>> pendingGl;
GLenum readGlError() {
    auto &a = api();
    EGLContext context = a.EglGetCurrentContext ? a.EglGetCurrentContext() : EGL_NO_CONTEXT;
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto found = pendingGl.find(context);
        if (found != pendingGl.end()) {
            GLenum result = found->second.front(); found->second.pop_front();
            if (found->second.empty()) pendingGl.erase(found);
            return result;
        }
    }
    auto original = glError.get();
    return original ? original() : GL_NO_ERROR;
}
EGLint readEglError() {
    auto original = eglError.get();
    EGLint actual = original ? original() : EGL_SUCCESS;
    EGLint result = actual != EGL_SUCCESS ? actual : pendingEgl;
    pendingEgl = EGL_SUCCESS;
    return result;
}
}
void registerErrorHooks() {
    addHook(hook("libGLESv2.so", "glGetError", readGlError, glError));
    addHook(hook("libEGL.so", "eglGetError", readEglError, eglError));
}
void finishErrorHooks() {
    installed = glError.get() && eglError.get() &&
        findOriginalSymbol("libGLESv2.so", "glGetError") != findSymbol("libGLESv2.so", "glGetError") &&
        findOriginalSymbol("libEGL.so", "eglGetError") != findSymbol("libEGL.so", "eglGetError");
    if (!installed) RTX_WARN("[LSFG.EGL] error-state hooks unavailable; GLES generation bypassed");
}
bool errorHooksReady() { return installed; }
bool glOkay(const char *stage) {
    bool okay = true;
    for (unsigned i = 0; i < 16; ++i) {
        GLenum error = api().GetError();
        if (error == GL_NO_ERROR) break;
        RTX_WARN("[LSFG.EGL] internal GL error stage=%s code=0x%x", stage, error); okay = false;
    }
    return okay;
}
void applicationEglError(EGLint error) { if (error != EGL_SUCCESS) pendingEgl = error; }
ErrorScope::ErrorScope() : context(api().EglGetCurrentContext()) {
    EGLint error = api().EglGetError();
    if (error != EGL_SUCCESS) pendingEgl = error;
    std::lock_guard<std::mutex> lock(mutex);
    for (unsigned i = 0; i < 16; ++i) {
        GLenum value = api().GetError();
        if (value == GL_NO_ERROR) break;
        pendingGl[context].push_back(value);
    }
}
ErrorScope::~ErrorScope() {
    if (api().EglGetCurrentContext() == context) glOkay("restore application state");
    api().EglGetError();
}
}
