#pragma once
// Internal types, state and helpers of the GLES effects (effects/gles*.cpp). Not part of the effects API: effects.h is.
#include "effects.h"
#include "shaders.h"
#include "upscale_shaders.h"
#include "fxaa_shaders.h"
#include "smaa_shaders.h"
#include "frame_blend_shaders.h"
#include "color_shaders.h"
#include "smaa_textures.h"
#include "../screen.h"
#include "../engine.h"
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <EGL/eglext.h>
#include <jni.h>
#include <android/log.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <map>
#include <memory>
#include <mutex>
#include <time.h>

namespace virtual_blur {
namespace gles_effects {
extern std::atomic<unsigned> generation;
uint64_t nowNs();
// State ownership and unclipped passes follow skia-motion-blur's gl_state.c.
constexpr GLenum flags[] = {GL_BLEND,
                            GL_SCISSOR_TEST,
                            GL_DEPTH_TEST,
                            GL_STENCIL_TEST,
                            GL_CULL_FACE,
                            GL_DITHER,
                            GL_RASTERIZER_DISCARD,
                            GL_SAMPLE_COVERAGE,
                            GL_SAMPLE_ALPHA_TO_COVERAGE};
struct Saved {
    GLint draw, read, viewport[4], program, vao, activeTexture, unpack;
    GLint textures[5], samplers[5];
    GLboolean mask[4], bits[9];
    Saved() {
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        glGetBooleanv(GL_COLOR_WRITEMASK, mask);
        for (int i = 0; i < 9; ++i) {
            bits[i] = glIsEnabled(flags[i]);
            glDisable(flags[i]);
        }
        for (int i = 0; i < 5; ++i) {
            glActiveTexture(GL_TEXTURE0 + i);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &textures[i]);
            glGetIntegerv(GL_SAMPLER_BINDING, &samplers[i]);
            glBindSampler(i, 0);
        }
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }
    ~Saved() {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, read);
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glUseProgram(program);
        glBindVertexArray(vao);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpack);
        glColorMask(mask[0], mask[1], mask[2], mask[3]);
        for (int i = 0; i < 9; ++i) {
            if (bits[i])
                glEnable(flags[i]);
            else
                glDisable(flags[i]);
        }
        for (int i = 0; i < 5; ++i) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, textures[i]);
            glBindSampler(i, samplers[i]);
        }
        glActiveTexture(activeTexture);
    }
};
// The window's color format, kept to make textures it can be copied into.
struct ColorFormat {
    GLenum internal = GL_RGBA8, format = GL_RGBA, type = GL_UNSIGNED_BYTE;
    bool srgb = false;
};
// A texture that can be drawn and blitted into through its own framebuffer.
struct Image {
    int width = 0, height = 0;
    ColorFormat color;
    GLuint texture = 0, fbo = 0;
    bool create(int width, int height, const ColorFormat& color = {}, GLenum filter = GL_LINEAR);
    void release() {
        if (texture) glDeleteTextures(1, &texture);
        if (fbo) glDeleteFramebuffers(1, &fbo);
        texture = fbo = 0;
        width = height = 0;
    }
};
// The window's back buffer (its bottom-left region) copied into a texture of
// the window's own format: what every effect reads.
struct WindowCopy : Image {
    // Copied with glBlitFramebuffer, a resolve, in place of glCopyTexSubImage2D.
    bool blit = false, mayBlit = false;
    // |mayBlit|: off for a window that may be stored pre-rotated, whose blits
    // read a rotated region.
    // |image|: the copy is itself blitted from.
    bool create(int width, int height, bool mayBlit, bool image = false);
    // Copies the current frame. A failure is logged under |tag| and is for good.
    bool take(const char* tag);
};
struct ColorState {
    WindowCopy copy;
    GLuint vao = 0, program = 0;
    GLint correction = -1, tone = -1, bands = -1, encoded = -1;
    bool failed = false, announced = false;
    void release() {
        copy.release();
        if (vao) glDeleteVertexArrays(1, &vao);
        if (program) glDeleteProgram(program);
        vao = program = 0;
    }
};
// Anti-aliasing programs and textures, and for passes into a texture its
// target. FXAA is one pass; SMAA writes edges, then blending weights, then
// blends the neighborhood into the target.
struct AntiAliasPass {
    Image target;
    // The target texture cannot be made: nothing works.
    bool failed = false;
    GLuint fxaaProgram = 0;
    GLint fxaaParams = -1, fxaaSize = -1, fxaaDecode = -1;
    bool fxaaFailed = false;
    GLuint smaaPrograms[3]{};
    GLint smaaMetrics[3]{-1, -1, -1}, smaaParams[3]{-1, -1, -1};
    Image edges, blend;
    GLuint area = 0, search = 0;
    bool smaaFailed = false;
    // The mode last logged as active.
    int announced = AntiAliasOff;
    void release() {
        for (Image* image : {&target, &edges, &blend}) image->release();
        if (fxaaProgram) glDeleteProgram(fxaaProgram);
        for (GLuint& program : smaaPrograms)
            if (program) {
                glDeleteProgram(program);
                program = 0;
            }
        for (GLuint* t : {&area, &search})
            if (*t) {
                glDeleteTextures(1, t);
                *t = 0;
            }
        fxaaProgram = 0;
    }
};
struct UpscaleState {
    int mode = UpscaleOff;
    // The game's reduced region of the window, or with |redirect| what it
    // renders into in place of the window (copy.fbo).
    WindowCopy copy;
    // Anti-aliasing of the input before it is upscaled.
    AntiAliasPass antiAlias;
    GLuint vao = 0, program = 0;
    // Depth and stencil of a redirect.
    GLuint depth = 0;
    GLint viewport = -1;
    // The game renders into copy.fbo in place of the window (see upscaleRedirectGles):
    // nothing is copied from the window.
    bool redirect = false;
    bool failed = false;
    bool announced = false;
    void release() {
        copy.release();
        if (depth) glDeleteRenderbuffers(1, &depth);
        if (vao) glDeleteVertexArrays(1, &vao);
        if (program) glDeleteProgram(program);
        depth = vao = program = 0;
        antiAlias.release();
    }
};
// Anti-aliasing of a window that is not upscaled.
struct AntiAliasState {
    WindowCopy copy;
    GLuint vao = 0;
    bool failed = false;
    AntiAliasPass pass;
    void release() {
        copy.release();
        if (vao) glDeleteVertexArrays(1, &vao);
        vao = 0;
        pass.release();
    }
};
// Frame blending of a window: its copy is blended into the history, which
// ping-pongs between two textures.
struct BlendState {
    WindowCopy copy;
    GLuint vao = 0, program = 0;
    Image history[2];
    GLint weight = -1;
    // The history texture holding the latest blend.
    int current = 0;
    uint64_t last = 0;
    unsigned version = 0;
    bool valid = false, failed = false, announced = false;
    void release() {
        copy.release();
        if (vao) glDeleteVertexArrays(1, &vao);
        if (program) glDeleteProgram(program);
        for (Image& image : history) image.release();
        vao = program = 0;
        valid = false;
    }
};
using Key = std::pair<EGLContext, EGLSurface>;
extern std::mutex registry;
// An effect's states, one per context and surface. GL objects can be deleted
// only while their context is current: a state whose surface goes under another
// context is retired until its own is.
template <class T>
struct States {
    std::map<Key, std::unique_ptr<T>> live;
    std::multimap<EGLContext, std::unique_ptr<T>> retired;
    // |context| is current: delete what was waiting for it.
    void collect(EGLContext context) {
        auto pending = retired.equal_range(context);
        for (auto it = pending.first; it != pending.second; ++it) it->second->release();
        retired.erase(pending.first, pending.second);
    }
    void releaseSurface(EGLSurface surface) {
        for (auto it = live.begin(); it != live.end();) {
            if (it->first.second != surface) {
                ++it;
                continue;
            }
            if (it->first.first == eglGetCurrentContext())
                it->second->release();
            else
                retired.emplace(it->first.first, std::move(it->second));
            it = live.erase(it);
        }
    }
    // The state of the current |context| and |surface|, none when it has to
    // be made: also when there is one that |fits| turns down.
    template <class Fits>
    std::unique_ptr<T>& find(EGLContext context, EGLSurface surface, Fits fits) {
        auto& state = live[{context, surface}];
        if (state && !fits(*state)) {
            state->release();
            state.reset();
        }
        return state;
    }
    // The objects of a context that is not current go with it.
    void releaseContext(EGLContext context) {
        const bool current = eglGetCurrentContext() == context;
        for (auto it = live.begin(); it != live.end();) {
            if (it->first.first != context) {
                ++it;
                continue;
            }
            if (current) it->second->release();
            it = live.erase(it);
        }
        if (current)
            collect(context);
        else
            retired.erase(context);
    }
};
extern States<ColorState> colorStates;
extern States<UpscaleState> upscaleStates;
extern States<AntiAliasState> antiAliasStates;
extern States<BlendState> blendStates;
void drainErrors();
GLuint program(const char* fragment, const char* version = "#version 300 es\n");
// The window's color format, read with the window bound: a copy into the
// source texture, a multisample resolve and a redirect must all match it.
struct WindowFormat {
    ColorFormat color;
    GLint samples = 0;
    bool alpha = true;
    // More than the 10 bits a channel the effects keep (a float window).
    bool deep = false;
};
WindowFormat windowFormat();
GLuint sourceTexture(const ColorFormat& f, int width, int height, GLenum filter = GL_LINEAR);
// While this lives, draws into framebuffer 0 go to the back buffer, whatever
// draw buffer the game chose for it.
struct WindowTarget {
    GLint before = GL_BACK;
    WindowTarget() {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glGetIntegerv(GL_DRAW_BUFFER0, &before);
        set(GL_BACK);
    }
    ~WindowTarget() {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        set(GLenum(before));
    }
    static void set(GLenum buffer) { glDrawBuffers(1, &buffer); }
};
bool gameStateActive();
EGLContext effectContext(EGLDisplay display, EGLSurface surface, EGLint& width, EGLint& height);
}  // namespace gles_effects
using namespace gles_effects;

Settings settings();
bool colorCorrectionEnabled();
int antiAliasing();
void smaaParameters(const Settings& options, float out[4]);
void fxaaParameters(const Settings& options, float out[4]);
bool currentContextSupportsGles3(EGLDisplay display);
void releaseSurface(EGLDisplay, EGLSurface surface);
void releaseContext(EGLContext context);
}  // namespace virtual_blur
