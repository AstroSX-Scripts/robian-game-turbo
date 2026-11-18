#include "gles.h"
#include "../lsfg/gles/state.h"
#include "../lsfg/gles/errors.h"
#include "../settings.h"
#include "../log.h"
#include "motion_blur_shaders.h"

namespace rtx::blur {
struct Gles {
    GLuint frames[2]{}, flow = 0, framebuffer = 0, programs[2]{};
    GLint extent[2]{}, strength = -1, debug = -1;
    unsigned write = 0;
    uint64_t last = 0;
    bool history = false, failed = false, announced = false;
};
namespace {
using lsfg::gles::api;
GLuint shader(GLenum type, const char *source) {
    auto &a = api(); GLuint value = a.CreateShader(type);
    a.ShaderSource(value, 1, &source, nullptr); a.CompileShader(value);
    GLint okay = 0; a.GetShaderiv(value, GL_COMPILE_STATUS, &okay);
    if (!okay) {
        char error[512]{}; a.GetShaderInfoLog(value, sizeof(error), nullptr, error);
        RTX_WARN("[MotionBlur.EGL] shader compilation failed: %s", error); a.DeleteShader(value); return 0;
    }
    return value;
}
GLuint program(const char *fragment) {
    const char *vertex = "#version 300 es\nprecision highp float;out vec2 uv;void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);uv=p;gl_Position=vec4(p*2.0-1.0,0.0,1.0);}";
    auto &a = api(); GLuint v = shader(GL_VERTEX_SHADER, vertex), f = shader(GL_FRAGMENT_SHADER, fragment);
    if (!v || !f) { if (v) a.DeleteShader(v); if (f) a.DeleteShader(f); return 0; }
    GLuint p = a.CreateProgram(); a.AttachShader(p, v); a.AttachShader(p, f); a.LinkProgram(p);
    a.DeleteShader(v); a.DeleteShader(f);
    GLint okay = 0; a.GetProgramiv(p, GL_LINK_STATUS, &okay);
    if (!okay) {
        char error[512]{}; a.GetProgramInfoLog(p, sizeof(error), nullptr, error);
        RTX_WARN("[MotionBlur.EGL] program link failed: %s", error); a.DeleteProgram(p); return 0;
    }
    a.UseProgram(p);
    const char *names[] = {"previousFrame", "currentFrame", "flowFrame"};
    for (GLint i = 0; i < 3; ++i) a.Uniform1i(a.GetUniformLocation(p, names[i]), i);
    return p;
}
void bind(unsigned unit, GLuint texture) { auto &a = api(); a.ActiveTexture(GL_TEXTURE0 + unit); a.BindTexture(GL_TEXTURE_2D, texture); }
bool texture(GLuint &name, uint32_t width, uint32_t height) {
    auto &a = api(); a.GenTextures(1, &name); a.BindTexture(GL_TEXTURE_2D, name);
    a.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return lsfg::gles::glOkay("motion blur texture allocation");
}
bool target(Gles &g, GLuint texture) {
    auto &a = api(); a.BindFramebuffer(GL_DRAW_FRAMEBUFFER, g.framebuffer);
    a.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    return a.CheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}
bool initialize(lsfg::gles::State &s, Gles &g) {
    auto &a = api(); a.ActiveTexture(GL_TEXTURE0); a.GenFramebuffers(1, &g.framebuffer);
    for (auto &frame : g.frames) if (!texture(frame, s.extent.width, s.extent.height) || !target(g, frame)) return false;
    if (!texture(g.flow, (s.extent.width + 15) / 16, (s.extent.height + 15) / 16) || !target(g, g.flow)) return false;
    g.programs[0] = program(motionFragment); g.programs[1] = program(resolveFragment);
    if (!g.programs[0] || !g.programs[1]) return false;
    for (unsigned i = 0; i < 2; ++i) g.extent[i] = a.GetUniformLocation(g.programs[i], "mbExtent");
    g.strength = a.GetUniformLocation(g.programs[1], "mbStrength");
    g.debug = a.GetUniformLocation(g.programs[1], "mbDebug");
    return lsfg::gles::glOkay("motion blur initialization");
}
}
bool availableGles(const lsfg::gles::State &s) { return motionBlurEnabled() && (!s.blur || !s.blur->failed); }
void drawGles(lsfg::gles::State &s) {
    if (!availableGles(s)) return;
    auto &a = api();
    if (!s.blur) {
        s.blur = std::make_shared<Gles>(); s.blur->failed = !initialize(s, *s.blur);
        if (s.blur->failed) RTX_WARN("[MotionBlur.EGL] setup failed; unmodified presentation retained");
    }
    auto &g = *s.blur;
    if (g.failed) { a.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0); return; }
    uint64_t now = fg::nowNs();
    if (g.last && now - g.last > 250000000ull) g.history = false;
    g.last = now;
    a.Disable(GL_SCISSOR_TEST); a.Disable(GL_BLEND); a.Disable(GL_DEPTH_TEST); a.Disable(GL_STENCIL_TEST); a.Disable(GL_CULL_FACE);
    a.BindFramebuffer(GL_READ_FRAMEBUFFER, 0); a.ReadBuffer(GL_BACK);
    if (!target(g, g.frames[g.write])) {
        g.failed = true; a.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        RTX_WARN("[MotionBlur.EGL] incomplete capture framebuffer; effect disabled"); return;
    }
    a.BlitFramebuffer(0, 0, s.extent.width, s.extent.height, 0, 0, s.extent.width, s.extent.height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    a.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    if (!lsfg::gles::glOkay("motion blur capture")) { g.failed = true; RTX_WARN("[MotionBlur.EGL] capture failed; effect disabled"); return; }
    unsigned current = g.write; g.write = 1 - g.write;
    if (!g.history) { g.history = true; return; }
    bind(0, g.frames[1 - current]); bind(1, g.frames[current]);
    bool okay = target(g, g.flow);
    if (okay) {
        a.UseProgram(g.programs[0]); a.Uniform2f(g.extent[0], s.extent.width, s.extent.height);
        a.Viewport(0, 0, (s.extent.width + 15) / 16, (s.extent.height + 15) / 16); a.DrawArrays(GL_TRIANGLES, 0, 3);
        okay = lsfg::gles::glOkay("motion blur motion estimation");
    }
    a.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    if (okay) {
        bind(2, g.flow); a.UseProgram(g.programs[1]); a.Uniform2f(g.extent[1], s.extent.width, s.extent.height);
        a.Uniform1f(g.strength, settings().motionBlurStrength); a.Uniform1f(g.debug, float(settings().motionBlurDebug));
        a.Viewport(0, 0, s.extent.width, s.extent.height); a.DrawArrays(GL_TRIANGLES, 0, 3);
        okay = lsfg::gles::glOkay("motion blur resolve");
    }
    if (!okay) {
        g.failed = true;
        bool restored = s.draw(g.frames[current]);
        if (!restored) { s.disabled = true; lsfg::gles::applicationEglError(EGL_CONTEXT_LOST); }
        RTX_WARN("[MotionBlur.EGL] drawing failed; raw frame restored=%d, effect disabled", int(restored)); return;
    }
    if (!g.announced) {
        g.announced = true;
        RTX_INFO("[MotionBlur.EGL] active strength=%.2f extent=%ux%u surface=%p context=%p; directional 9-tap filter enqueued before overlay; strength and estimated motion determine visible blur, no generated FPS", settings().motionBlurStrength, s.extent.width, s.extent.height, s.surface, s.context);
    }
}
void releaseGles(lsfg::gles::State &s, bool bound) {
    if (!s.blur) return;
    auto &g = *s.blur; auto &a = lsfg::gles::api();
    if (bound) {
        a.DeleteTextures(2, g.frames); if (g.flow) a.DeleteTextures(1, &g.flow);
        for (auto program : g.programs) if (program) a.DeleteProgram(program);
        if (g.framebuffer) a.DeleteFramebuffers(1, &g.framebuffer);
    }
    s.blur.reset();
}
}
