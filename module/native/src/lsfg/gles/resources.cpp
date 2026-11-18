#include "state.h"
#include "errors.h"
#include "../../settings.h"
#include "../../log.h"
#include "../../null_fg/gles.h"
#include "../../overlay/gles.h"
#include "../../motion_blur/gles.h"
#include <fcntl.h>
#include <unistd.h>
#include <string>

namespace rtx::lsfg::gles {
namespace {
GLuint shader(GLenum type, const char *source) {
    auto &a = api();
    GLuint value = a.CreateShader(type);
    a.ShaderSource(value, 1, &source, nullptr); a.CompileShader(value);
    GLint okay = 0; a.GetShaderiv(value, GL_COMPILE_STATUS, &okay);
    if (!okay) {
        char error[512]{}; a.GetShaderInfoLog(value, sizeof(error), nullptr, error);
        RTX_WARN("[LSFG.EGL] presentation shader compilation failed: %s", error);
        a.DeleteShader(value); return 0;
    }
    return value;
}
bool createProgram(State &s) {
    auto &a = api();
    const char *vertex = "#version 300 es\nprecision highp float;out vec2 uv;void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);uv=p;gl_Position=vec4(p*2.0-1.0,0.0,1.0);}";
    const char *fragment = "#version 300 es\nprecision highp float;in vec2 uv;uniform sampler2D frame;out vec4 color;void main(){color=texture(frame,uv);}";
    GLuint v = shader(GL_VERTEX_SHADER, vertex), f = shader(GL_FRAGMENT_SHADER, fragment);
    if (!v || !f) { if (v) a.DeleteShader(v); if (f) a.DeleteShader(f); return false; }
    s.program = a.CreateProgram(); a.AttachShader(s.program, v); a.AttachShader(s.program, f); a.LinkProgram(s.program);
    a.DeleteShader(v); a.DeleteShader(f);
    GLint okay = 0; a.GetProgramiv(s.program, GL_LINK_STATUS, &okay);
    if (!okay) { char error[512]{}; a.GetProgramInfoLog(s.program, sizeof(error), nullptr, error); RTX_WARN("[LSFG.EGL] presentation program link failed: %s", error); }
    if (okay) { a.UseProgram(s.program); a.Uniform1i(a.GetUniformLocation(s.program, "frame"), 0); }
    return okay;
}
}
bool createShared(State &s, SharedImage &image, VkImageUsageFlags usage) {
    auto &a = api();
    AHardwareBuffer_Desc desc{};
    desc.width = s.extent.width; desc.height = s.extent.height; desc.layers = 1;
    desc.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
    desc.usage = s.gpu.bufferUsage;
    if (a.AllocateBuffer(&desc, &image.buffer) || !image.buffer) { RTX_WARN("[LSFG.EGL] AHardwareBuffer allocation failed"); return false; }
    if (!s.gpu.importImage(image, usage)) { RTX_WARN("[LSFG.EGL] AHardwareBuffer Vulkan import failed"); return false; }
    EGLClientBuffer client = a.NativeClientBuffer(image.buffer);
    if (!client) return false;
    const EGLint attrs[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
    image.egl = a.CreateImage(s.display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, client, attrs);
    if (image.egl == EGL_NO_IMAGE_KHR) return false;
    a.GenTextures(1, &image.texture); a.BindTexture(GL_TEXTURE_2D, image.texture);
    a.ImageTarget(GL_TEXTURE_2D, image.egl);
    a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    a.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return glOkay("AHB EGL image import");
}
void destroyShared(State &s, SharedImage &image) {
    if (image.texture) api().DeleteTextures(1, &image.texture);
    if (image.egl != EGL_NO_IMAGE_KHR) api().DestroyImage(s.display, image.egl);
    s.gpu.releaseImage(image);
    if (image.buffer) api().ReleaseBuffer(image.buffer);
    image = {};
}
bool State::bindPrivate(EGLSurface draw) { return api().EglMakeCurrent(display, draw, draw, context) == EGL_TRUE; }
bool State::initializePresentation() {
    if (presentationReady) return bindPrivate(pbuffer);
    auto &a = api();
    const EGLint contextAttrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    context = a.EglCreateContext(display, config, EGL_NO_CONTEXT, contextAttrs);
    if (context == EGL_NO_CONTEXT) return false;
    const EGLint surfaceAttrs[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    pbuffer = a.EglCreatePbufferSurface(display, config, surfaceAttrs);
    if (pbuffer == EGL_NO_SURFACE || !bindPrivate(pbuffer) || !createProgram(*this)) return false;
    presentationReady = true;
    return true;
}
bool State::initialize() {
    auto &a = api();
    if (!initializePresentation()) return false;
    if (!settings().nullFg && settings().lsfg.hdr) { RTX_WARN("[LSFG.EGL] HDR bridge unavailable; native presentation retained"); return false; }
    if (!settings().nullFg && !gpu.create(extent)) return false;
    if (settings().nullFg) {
        initialized = nullfg::initializeGles(*this);
        return initialized;
    }
    if (!createShared(*this, input, VK_IMAGE_USAGE_TRANSFER_SRC_BIT) ||
        !createShared(*this, output, VK_IMAGE_USAGE_TRANSFER_DST_BIT) || !gpu.initialize()) return false;
    auto &gl = api();
    gl.GenFramebuffers(1, &captureFramebuffer); gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, captureFramebuffer);
    gl.FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, input.texture, 0);
    bool complete = gl.CheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    if (!complete || !glOkay("private capture framebuffer")) return false;
    initialized = true;
    RTX_INFO("[LSFG.EGL] bridge ready: %ux%u x%u AHB GPU sharing + native fences; no CPU image readback",
        extent.width, extent.height, gpu.frame.multiplier);
    return true;
}
bool State::capture(int &descriptor) {
    auto &a = api();
    if (!waitFence(display, captureReadFd)) return false;
    a.BindFramebuffer(GL_READ_FRAMEBUFFER, 0); a.ReadBuffer(GL_BACK);
    a.BindFramebuffer(GL_DRAW_FRAMEBUFFER, captureFramebuffer); a.Disable(GL_SCISSOR_TEST);
    a.BlitFramebuffer(0, 0, extent.width, extent.height, 0, 0, extent.width, extent.height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    a.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    if (!glOkay("private native backbuffer capture")) { a.Finish(); return false; }
    descriptor = exportFence(display);
    if (descriptor < 0) { a.Finish(); return false; }
    if (cleanupCaptureFd >= 0) close(cleanupCaptureFd);
    cleanupCaptureFd = fcntl(descriptor, F_DUPFD_CLOEXEC, 0);
    if (cleanupCaptureFd < 0) { a.Finish(); return false; }
    return true;
}
bool State::draw(GLuint texture) {
    auto &a = api();
    a.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    a.Viewport(0, 0, extent.width, extent.height); a.UseProgram(program);
    a.ActiveTexture(GL_TEXTURE0); a.BindTexture(GL_TEXTURE_2D, texture);
    a.DrawArrays(GL_TRIANGLES, 0, 3);
    return glOkay("private presentation draw");
}
void State::release() {
    auto &a = api();
    gpu.finish();
    EGLDisplay previousDisplay = a.EglGetCurrentDisplay();
    EGLContext previousContext = a.EglGetCurrentContext();
    EGLSurface previousDraw = a.EglGetCurrentSurface(EGL_DRAW), previousRead = a.EglGetCurrentSurface(EGL_READ);
    bool bound = context != EGL_NO_CONTEXT && pbuffer != EGL_NO_SURFACE && bindPrivate(pbuffer);
    if (bound) {
        waitFence(display, cleanupCaptureFd); waitFence(display, readFd); waitFence(display, captureReadFd);
        a.Finish();
        overlay::releaseGles(*this, true);
        blur::releaseGles(*this, true);
        nullfg::releaseGles(*this, true);
        if (program) a.DeleteProgram(program);
        if (captureFramebuffer) a.DeleteFramebuffers(1, &captureFramebuffer);
        destroyShared(*this, input); destroyShared(*this, output);
    } else {
        overlay::releaseGles(*this, false);
        blur::releaseGles(*this, false);
        nullfg::releaseGles(*this, false);
        if (input.egl != EGL_NO_IMAGE_KHR) a.DestroyImage(display, input.egl);
        if (output.egl != EGL_NO_IMAGE_KHR) a.DestroyImage(display, output.egl);
        gpu.releaseImage(input); gpu.releaseImage(output);
        if (input.buffer) a.ReleaseBuffer(input.buffer);
        if (output.buffer) a.ReleaseBuffer(output.buffer);
    }
    if (bound) {
        EGLBoolean restored = previousContext != EGL_NO_CONTEXT && previousContext != context
            ? a.EglMakeCurrent(previousDisplay, previousDraw, previousRead, previousContext)
            : a.EglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (!restored) { RTX_ERROR("[LSFG.EGL] failed to restore EGL binding during resource release"); applicationEglError(EGL_CONTEXT_LOST); }
    }
    if (pbuffer != EGL_NO_SURFACE) a.EglDestroySurface(display, pbuffer);
    if (context != EGL_NO_CONTEXT) a.EglDestroyContext(display, context);
    for (int fd : {cleanupCaptureFd, readFd, captureReadFd}) if (fd >= 0) close(fd);
    cleanupCaptureFd = readFd = captureReadFd = -1;
    input = {}; output = {}; program = captureFramebuffer = 0;
    context = EGL_NO_CONTEXT; pbuffer = EGL_NO_SURFACE; initialized = presentationReady = false;
    gpu.destroy();
}
State::~State() { release(); }
}
