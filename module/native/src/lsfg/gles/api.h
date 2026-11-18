#pragma once
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <android/hardware_buffer.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>
#include <atomic>

#define LSFG_GL(X) X(GetIntegerv) X(GetString) X(GetStringi) X(GetError) X(IsEnabled) X(Enable) X(Disable) \
 X(GenFramebuffers) X(DeleteFramebuffers) X(BindFramebuffer) X(FramebufferTexture2D) X(CheckFramebufferStatus) \
 X(BlitFramebuffer) X(ReadBuffer) X(GenTextures) X(DeleteTextures) X(BindTexture) X(TexParameteri) X(ActiveTexture) \
 X(CreateShader) X(ShaderSource) X(CompileShader) X(GetShaderiv) X(GetShaderInfoLog) X(DeleteShader) \
 X(CreateProgram) X(AttachShader) X(LinkProgram) X(GetProgramiv) X(GetProgramInfoLog) X(DeleteProgram) \
 X(UseProgram) X(GetUniformLocation) X(Uniform1i) X(Viewport) X(DrawArrays) X(Flush) X(Finish)
#define LSFG_EGL(X) X(GetCurrentContext) X(GetCurrentDisplay) X(GetCurrentSurface) X(GetConfigAttrib) \
 X(GetConfigs) X(QueryContext) X(QuerySurface) X(QueryString) X(QueryAPI) X(GetError) \
 X(CreateContext) X(DestroyContext) X(CreatePbufferSurface) X(DestroySurface) X(MakeCurrent)
namespace rtx::lsfg::gles {
struct Api {
    std::atomic<bool> loaded{false};
    decltype(&glTexImage2D) TexImage2D = nullptr;
    decltype(&glTexSubImage2D) TexSubImage2D = nullptr;
    decltype(&glUniform2f) Uniform2f = nullptr;
    decltype(&glUniform1f) Uniform1f = nullptr;
    decltype(&glGenerateMipmap) GenerateMipmap = nullptr;
#define GL_DECLARE(name) decltype(&gl##name) name = nullptr;
    LSFG_GL(GL_DECLARE)
#undef GL_DECLARE
#define EGL_DECLARE(name) decltype(&egl##name) Egl##name = nullptr;
    LSFG_EGL(EGL_DECLARE)
#undef EGL_DECLARE
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC ImageTarget = nullptr;
    PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC NativeClientBuffer = nullptr;
    PFNEGLCREATEIMAGEKHRPROC CreateImage = nullptr;
    PFNEGLDESTROYIMAGEKHRPROC DestroyImage = nullptr;
    PFNEGLCREATESYNCKHRPROC CreateSync = nullptr;
    PFNEGLDESTROYSYNCKHRPROC DestroySync = nullptr;
    PFNEGLWAITSYNCKHRPROC WaitSync = nullptr;
    PFNEGLDUPNATIVEFENCEFDANDROIDPROC DupFence = nullptr;
    decltype(&AHardwareBuffer_allocate) AllocateBuffer = nullptr;
    decltype(&AHardwareBuffer_release) ReleaseBuffer = nullptr;
    PFN_vkGetInstanceProcAddr InstanceProc = nullptr;
    PFN_vkGetDeviceProcAddr DeviceProc = nullptr;
    bool load();
};
Api &api();
bool extension(const char *list, const char *name);
int exportFence(EGLDisplay display);
bool waitFence(EGLDisplay display, int &descriptor);
EGLSyncKHR contextFence(EGLDisplay display);
bool waitContextFence(EGLDisplay display, EGLSyncKHR &sync);
}
