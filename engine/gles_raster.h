#pragma once
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <cmath>
#include <map>
#include <mutex>

namespace robian {
struct RasterSize {
    int sourceWidth, sourceHeight, width, height;
};

// Keep the application's coordinate system while rasterizing into a smaller window.
// Offscreen framebuffers retain their own sizes and unscaled viewport/scissor state.
class GlesRaster {
public:
    using Rectangle = void (*)(GLint, GLint, GLsizei, GLsizei);
    Rectangle viewportOriginal = nullptr, scissorOriginal = nullptr;
    void (*bindOriginal)(GLenum, GLuint) = nullptr;
    void (*getInteger)(GLenum, GLint*) = nullptr;
    EGLContext (*currentContext)() = nullptr;
    bool (*size)(RasterSize&) = nullptr;

    void viewport(GLint x, GLint y, GLsizei w, GLsizei h) {
        if (!ready() || w < 0 || h < 0) {
            viewportOriginal(x, y, w, h);
            return;
        }
        std::lock_guard<std::mutex> lock(mutex);
        auto& state = states[currentContext()];
        state.viewport = {x, y, w, h};
        state.hasViewport = true;
        apply(state);
    }
    void scissor(GLint x, GLint y, GLsizei w, GLsizei h) {
        if (!ready() || w < 0 || h < 0) {
            scissorOriginal(x, y, w, h);
            return;
        }
        std::lock_guard<std::mutex> lock(mutex);
        auto& state = states[currentContext()];
        state.scissor = {x, y, w, h};
        state.hasScissor = true;
        apply(state);
    }
    void bind(GLenum target, GLuint framebuffer) {
        bindOriginal(target, framebuffer);
        if (!ready()) return;
        std::lock_guard<std::mutex> lock(mutex);
        auto found = states.find(currentContext());
        if (found != states.end()) apply(found->second);
    }
    // glGetIntegerv/glGetFloatv(GL_VIEWPORT or GL_SCISSOR_BOX) must return what the
    // game set, not the scaled rectangle: games unproject touches with it, or save
    // and restore it (restoring a scaled rectangle would scale it a second time).
    // Before the game sets a viewport, a reduced window reports its source size,
    // matching the coordinates it receives touches in.
    bool query(GLenum name, GLint out[4]) {
        if ((name != GL_VIEWPORT && name != GL_SCISSOR_BOX) || !ready()) return false;
        std::lock_guard<std::mutex> lock(mutex);
        auto found = states.find(currentContext());
        if (found != states.end()) {
            const State& state = found->second;
            if (name == GL_VIEWPORT && state.hasViewport) return copy(state.viewport, out);
            if (name == GL_SCISSOR_BOX && state.hasScissor) return copy(state.scissor, out);
        }
        RasterSize dimensions{};
        if (!size(dimensions) || dimensions.sourceWidth <= 0 || dimensions.sourceHeight <= 0 ||
            (dimensions.sourceWidth == dimensions.width && dimensions.sourceHeight == dimensions.height))
            return false;
        return copy({0, 0, dimensions.sourceWidth, dimensions.sourceHeight}, out);
    }
    void forget(EGLContext context) {
        std::lock_guard<std::mutex> lock(mutex);
        states.erase(context);
    }

private:
    struct Rect {
        GLint x = 0, y = 0;
        GLsizei width = 0, height = 0;
    };
    struct State {
        Rect viewport, scissor;
        bool hasViewport = false, hasScissor = false, logical = false;
    };
    std::mutex mutex;
    std::map<EGLContext, State> states;
    bool ready() const {
        return viewportOriginal && scissorOriginal && getInteger && currentContext &&
               currentContext() != EGL_NO_CONTEXT && size;
    }
    static bool copy(const Rect& rect, GLint out[4]) {
        out[0] = rect.x;
        out[1] = rect.y;
        out[2] = rect.width;
        out[3] = rect.height;
        return true;
    }
    static Rect scaled(Rect rect, double sx, double sy) {
        GLint left = std::lround(rect.x * sx), bottom = std::lround(rect.y * sy);
        GLint right = std::lround((double(rect.x) + rect.width) * sx);
        GLint top = std::lround((double(rect.y) + rect.height) * sy);
        return {left, bottom, right - left, top - bottom};
    }
    void apply(State& state) {
        RasterSize dimensions{};
        GLint framebuffer = 0;
        getInteger(GL_FRAMEBUFFER_BINDING, &framebuffer);
        bool window = framebuffer == 0 && size(dimensions) && dimensions.width > 0 && dimensions.height > 0 &&
                      dimensions.sourceWidth > 0 && dimensions.sourceHeight > 0;
        double sx = 1, sy = 1;
        if (window && state.hasViewport) {
            const auto& vp = state.viewport;
            bool fullTarget = vp.x == 0 && vp.y == 0 && vp.width == dimensions.width && vp.height == dimensions.height;
            bool fullSource =
                vp.x == 0 && vp.y == 0 && vp.width == dimensions.sourceWidth && vp.height == dimensions.sourceHeight;
            if (fullTarget)
                state.logical = false;
            else if (fullSource || double(vp.x) + vp.width > dimensions.width ||
                     double(vp.y) + vp.height > dimensions.height)
                state.logical = true;
            if (state.logical) {
                sx = double(dimensions.width) / dimensions.sourceWidth;
                sy = double(dimensions.height) / dimensions.sourceHeight;
            }
        }
        if (state.hasViewport) {
            Rect rect = scaled(state.viewport, sx, sy);
            viewportOriginal(rect.x, rect.y, rect.width, rect.height);
        }
        if (state.hasScissor) {
            Rect rect = scaled(state.scissor, sx, sy);
            scissorOriginal(rect.x, rect.y, rect.width, rect.height);
        }
    }
};
}  // namespace robian
