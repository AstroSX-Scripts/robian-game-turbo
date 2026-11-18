#include "gles.h"
#include "../lsfg/gles/state.h"
#include "../lsfg/gles/errors.h"
#include "../fps_limiter.h"
#include "../log.h"
#include "../settings.h"
#include "../overlay/gles.h"
#include "../presentation/gles.h"
#include "null_fg_shaders.h"

namespace rtx::nullfg {
using lsfg::gles::api;
using lsfg::gles::glOkay;
struct Gles {
    GLuint history[2]{}, flow[2]{}, programs[2]{}, framebuffer = 0;
    GLint extent[2]{}, direction = -1;
    uint32_t width = 0, height = 0;
};
namespace {
GLuint compile(GLenum type, const char *source) {
    auto &a = api(); GLuint shader = a.CreateShader(type);
    a.ShaderSource(shader, 1, &source, nullptr); a.CompileShader(shader);
    GLint status = 0; a.GetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (!status) {
        char log[768]{}; a.GetShaderInfoLog(shader, sizeof(log), nullptr, log);
        RTX_WARN("[NullFG.EGL] shader compilation failed: %s", log); a.DeleteShader(shader); return 0;
    }
    return shader;
}
GLuint program(const char *fragment) {
    const char *vertex = "#version 300 es\nprecision highp float;out vec2 uv;void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);uv=p;gl_Position=vec4(p*2.0-1.0,0.0,1.0);}";
    auto &a = api(); GLuint v = compile(GL_VERTEX_SHADER, vertex), f = compile(GL_FRAGMENT_SHADER, fragment);
    if (!v || !f) { if (v) a.DeleteShader(v); if (f) a.DeleteShader(f); return 0; }
    GLuint p = a.CreateProgram(); a.AttachShader(p, v); a.AttachShader(p, f); a.LinkProgram(p);
    a.DeleteShader(v); a.DeleteShader(f);
    GLint status = 0; a.GetProgramiv(p, GL_LINK_STATUS, &status);
    if (!status) {
        char log[768]{}; a.GetProgramInfoLog(p, sizeof(log), nullptr, log);
        RTX_WARN("[NullFG.EGL] program link failed: %s", log); a.DeleteProgram(p); return 0;
    }
    a.UseProgram(p);
    const char *names[] = {"previousFrame", "currentFrame", "forwardFlow", "backwardFlow"};
    for (GLint i = 0; i < 4; ++i) a.Uniform1i(a.GetUniformLocation(p, names[i]), i);
    return p;
}
bool texture(GLuint &name, uint32_t width, uint32_t height, bool mipmaps = false) {
    auto &a = api(); a.GenTextures(1, &name); a.BindTexture(GL_TEXTURE_2D, name);
    a.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mipmaps ? GL_LINEAR_MIPMAP_NEAREST : GL_LINEAR);
    a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, mipmaps ? 2 : 0);
    a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    if (mipmaps) a.GenerateMipmap(GL_TEXTURE_2D);
    a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return glOkay("NullFG texture allocation");
}
bool target(Gles &g, GLuint texture, bool validate = false) {
    auto &a = api(); a.BindFramebuffer(GL_DRAW_FRAMEBUFFER, g.framebuffer);
    a.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    return !validate || a.CheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}
void bind(GLint unit, GLuint texture) { auto &a = api(); a.ActiveTexture(GL_TEXTURE0 + unit); a.BindTexture(GL_TEXTURE_2D, texture); }
}
bool initializeGles(lsfg::gles::State &state) {
    state.nullfg = std::make_shared<Gles>(); auto &g = *state.nullfg; auto &a = api();
    bool blending = nullFgFrameBlending();
    if (!blending) { g.width = (state.extent.width + 7) / 8; g.height = (state.extent.height + 7) / 8; }
    a.GenFramebuffers(1, &g.framebuffer);
    for (auto &name : g.history) if (!texture(name, state.extent.width, state.extent.height, !blending) || !target(g, name, true)) return false;
    if (!blending) {
        for (auto &name : g.flow) if (!texture(name, g.width, g.height) || !target(g, name, true)) return false;
        g.programs[0] = program(motionFragment);
        if (!g.programs[0]) return false;
    }
    g.programs[1] = program(blending ? blendFragment : resolveFragment);
    if (!g.programs[1]) return false;
    for (unsigned i = 0; i < 2; ++i) if (g.programs[i]) g.extent[i] = a.GetUniformLocation(g.programs[i], "nfExtent");
    if (!blending) g.direction = a.GetUniformLocation(g.programs[0], "reverseFlow");
    a.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    RTX_INFO("[NullFG.EGL] ready x2: method=%s native=%ux%u flow=%ux%u; GLES-only GPU path, no Vulkan/AHB/DLL or CPU image readback",
        blending ? "blend" : "motion", state.extent.width, state.extent.height, g.width, g.height);
    return glOkay("NullFG initialization");
}
bool presentGles(lsfg::gles::State &state, decltype(&eglSwapBuffers) swap, EGLBoolean &result) {
    auto &g = *state.nullfg; auto &s = state.gpu.frame; auto &a = api();
    uint64_t started = fg::nowNs();
    a.Disable(GL_SCISSOR_TEST); a.BindFramebuffer(GL_READ_FRAMEBUFFER, 0); a.ReadBuffer(GL_BACK);
    if (!target(g, g.history[s.writeIndex])) { state.disabled = true; return false; }
    a.BlitFramebuffer(0, 0, state.extent.width, state.extent.height, 0, 0, state.extent.width, state.extent.height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    a.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    if (!nullFgFrameBlending()) { bind(0, g.history[s.writeIndex]); a.GenerateMipmap(GL_TEXTURE_2D); }
    if (!glOkay("NullFG capture")) { state.disabled = true; return false; }
    s.performance.capture.add(fg::nowNs() - started);
    bool history = s.history;
    s.history = true;
    unsigned current = s.writeIndex; s.writeIndex = 1 - s.writeIndex;
    if (!history || !fg::generatedFrameBudget(s)) {
        overlay::drawGles(state);
        started = fg::nowNs(); paceFrame(); result = display::swapGles(state, swap, display::Kind::Native);
        s.performance.present.add(fg::nowNs() - started);
        if (result == EGL_TRUE) ++s.nativePresents;
        else { state.disabled = true; lsfg::gles::applicationEglError(a.EglGetError()); }
        return true;
    }
    bind(0, g.history[1 - current]); bind(1, g.history[current]);
    bool okay = true;
    if (!nullFgFrameBlending()) {
        started = fg::nowNs();
        a.UseProgram(g.programs[0]); a.Uniform2f(g.extent[0], state.extent.width, state.extent.height);
        a.Viewport(0, 0, g.width, g.height);
        for (unsigned direction = 0; direction < 2; ++direction) {
            if (!target(g, g.flow[direction])) { okay = false; break; }
            a.Uniform1i(g.direction, direction == 0 ? 1 : 0); a.DrawArrays(GL_TRIANGLES, 0, 3);
        }
        okay = okay && glOkay("NullFG motion");
        s.performance.motion.add(fg::nowNs() - started);
    }
    if (okay) {
        started = fg::nowNs();
        a.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0); a.Viewport(0, 0, state.extent.width, state.extent.height);
        a.UseProgram(g.programs[1]); a.Uniform2f(g.extent[1], state.extent.width, state.extent.height);
        if (!nullFgFrameBlending()) { bind(2, g.flow[0]); bind(3, g.flow[1]); }
        a.DrawArrays(GL_TRIANGLES, 0, 3);
        okay = glOkay("NullFG midpoint resolve");
        s.performance.interpolation.add(fg::nowNs() - started);
    }
    if (okay) {
        overlay::drawGles(state);
        started = fg::nowNs();
        EGLBoolean mid = display::swapGles(state, swap, display::Kind::Generated);
        s.performance.present.add(fg::nowNs() - started);
        if (mid == EGL_TRUE) {
            ++s.generatedPresents;
            if (s.generatedPresents == 1) RTX_INFO("[NullFG.EGL] first midpoint submitted method=%s; maxMultiplier=x2, not app-rendered or displayed FPS", nullFgFrameBlending() ? "blend" : "motion");
        } else { a.EglGetError(); okay = false; }
    }
    if (!okay) { state.disabled = true; s.history = false; RTX_WARN("[NullFG.EGL] generation failed; restoring captured native image"); }
    if (!state.draw(g.history[current])) { state.disabled = true; result = EGL_FALSE; lsfg::gles::applicationEglError(EGL_CONTEXT_LOST); return true; }
    overlay::drawGles(state);
    started = fg::nowNs(); paceFrame(); result = display::swapGles(state, swap, display::Kind::Native);
    s.performance.present.add(fg::nowNs() - started);
    if (result == EGL_TRUE) ++s.nativePresents;
    else { state.disabled = true; lsfg::gles::applicationEglError(a.EglGetError()); }
    return true;
}
void releaseGles(lsfg::gles::State &state, bool bound) {
    if (!state.nullfg) return;
    auto &g = *state.nullfg; auto &a = api();
    if (bound) {
        for (auto p : g.programs) if (p) a.DeleteProgram(p);
        a.DeleteTextures(2, g.history); a.DeleteTextures(2, g.flow);
        if (g.framebuffer) a.DeleteFramebuffers(1, &g.framebuffer);
    }
    state.nullfg.reset();
}
}
