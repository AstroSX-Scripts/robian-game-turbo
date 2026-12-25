#pragma once
// Force-included into every source of the frame generation device tests,
// Interpolator.cpp included (-include gl_loader.h). The tests link no
// graphics library: on the phone they open the system driver by its full path
// (/system/lib64/libEGL.so, libGLESv3.so) so a libEGL from Termux (Mesa) can
// never be picked up instead, whatever LD_LIBRARY_PATH says. Each name below
// expands to `(*pointer)`, so calls and casts keep working unchanged, the way
// shared/native/engine/GlRuntime.h does it for the Magisk build.
#ifdef __cplusplus
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <GLES3/gl3.h>
#include <GLES3/gl31.h>
#include <string>

namespace fgtest::gl {
#define FGTEST_EGL(name) extern decltype(&::name) name;
#define FGTEST_GLES(name) extern decltype(&::name) name;
#include "gl_functions.inc"
#undef FGTEST_EGL
#undef FGTEST_GLES

struct Libraries {
    std::string egl, gles;  // files the functions were loaded from
};
// Opens the driver and fills every pointer. Safe to call again. On failure
// |error| says which library or function is missing.
bool load(Libraries& libraries, std::string& error);
}  // namespace fgtest::gl

#ifndef FGTEST_GL_LOADER_IMPL
#define eglBindAPI (*fgtest::gl::eglBindAPI)
#define eglChooseConfig (*fgtest::gl::eglChooseConfig)
#define eglCreateContext (*fgtest::gl::eglCreateContext)
#define eglCreatePbufferSurface (*fgtest::gl::eglCreatePbufferSurface)
#define eglDestroyContext (*fgtest::gl::eglDestroyContext)
#define eglDestroySurface (*fgtest::gl::eglDestroySurface)
#define eglGetConfigAttrib (*fgtest::gl::eglGetConfigAttrib)
#define eglGetCurrentContext (*fgtest::gl::eglGetCurrentContext)
#define eglGetDisplay (*fgtest::gl::eglGetDisplay)
#define eglGetError (*fgtest::gl::eglGetError)
#define eglGetProcAddress (*fgtest::gl::eglGetProcAddress)
#define eglInitialize (*fgtest::gl::eglInitialize)
#define eglMakeCurrent (*fgtest::gl::eglMakeCurrent)
#define eglQueryContext (*fgtest::gl::eglQueryContext)
#define eglQueryString (*fgtest::gl::eglQueryString)
#define eglReleaseThread (*fgtest::gl::eglReleaseThread)
#define eglSwapBuffers (*fgtest::gl::eglSwapBuffers)
#define eglTerminate (*fgtest::gl::eglTerminate)
#define glActiveTexture (*fgtest::gl::glActiveTexture)
#define glAttachShader (*fgtest::gl::glAttachShader)
#define glBeginQuery (*fgtest::gl::glBeginQuery)
#define glBindAttribLocation (*fgtest::gl::glBindAttribLocation)
#define glBindBuffer (*fgtest::gl::glBindBuffer)
#define glBindBufferBase (*fgtest::gl::glBindBufferBase)
#define glBindFramebuffer (*fgtest::gl::glBindFramebuffer)
#define glBindImageTexture (*fgtest::gl::glBindImageTexture)
#define glBindRenderbuffer (*fgtest::gl::glBindRenderbuffer)
#define glBindTexture (*fgtest::gl::glBindTexture)
#define glBindVertexArray (*fgtest::gl::glBindVertexArray)
#define glBlendColor (*fgtest::gl::glBlendColor)
#define glBlendFunc (*fgtest::gl::glBlendFunc)
#define glBlitFramebuffer (*fgtest::gl::glBlitFramebuffer)
#define glBufferData (*fgtest::gl::glBufferData)
#define glCheckFramebufferStatus (*fgtest::gl::glCheckFramebufferStatus)
#define glClear (*fgtest::gl::glClear)
#define glClearColor (*fgtest::gl::glClearColor)
#define glClearDepthf (*fgtest::gl::glClearDepthf)
#define glClientWaitSync (*fgtest::gl::glClientWaitSync)
#define glCompileShader (*fgtest::gl::glCompileShader)
#define glCreateProgram (*fgtest::gl::glCreateProgram)
#define glCreateShader (*fgtest::gl::glCreateShader)
#define glDeleteBuffers (*fgtest::gl::glDeleteBuffers)
#define glDeleteFramebuffers (*fgtest::gl::glDeleteFramebuffers)
#define glDeleteProgram (*fgtest::gl::glDeleteProgram)
#define glDeleteQueries (*fgtest::gl::glDeleteQueries)
#define glDeleteRenderbuffers (*fgtest::gl::glDeleteRenderbuffers)
#define glDeleteShader (*fgtest::gl::glDeleteShader)
#define glDeleteSync (*fgtest::gl::glDeleteSync)
#define glDeleteTextures (*fgtest::gl::glDeleteTextures)
#define glDeleteVertexArrays (*fgtest::gl::glDeleteVertexArrays)
#define glDepthFunc (*fgtest::gl::glDepthFunc)
#define glDepthMask (*fgtest::gl::glDepthMask)
#define glDisable (*fgtest::gl::glDisable)
#define glDispatchCompute (*fgtest::gl::glDispatchCompute)
#define glDrawArrays (*fgtest::gl::glDrawArrays)
#define glEnable (*fgtest::gl::glEnable)
#define glEnableVertexAttribArray (*fgtest::gl::glEnableVertexAttribArray)
#define glEndQuery (*fgtest::gl::glEndQuery)
#define glFenceSync (*fgtest::gl::glFenceSync)
#define glFinish (*fgtest::gl::glFinish)
#define glFlush (*fgtest::gl::glFlush)
#define glFramebufferRenderbuffer (*fgtest::gl::glFramebufferRenderbuffer)
#define glFramebufferTexture2D (*fgtest::gl::glFramebufferTexture2D)
#define glGenBuffers (*fgtest::gl::glGenBuffers)
#define glGenFramebuffers (*fgtest::gl::glGenFramebuffers)
#define glGenQueries (*fgtest::gl::glGenQueries)
#define glGenRenderbuffers (*fgtest::gl::glGenRenderbuffers)
#define glGenTextures (*fgtest::gl::glGenTextures)
#define glGenVertexArrays (*fgtest::gl::glGenVertexArrays)
#define glGetActiveAttrib (*fgtest::gl::glGetActiveAttrib)
#define glGetActiveUniform (*fgtest::gl::glGetActiveUniform)
#define glGetActiveUniformBlockName (*fgtest::gl::glGetActiveUniformBlockName)
#define glGetActiveUniformBlockiv (*fgtest::gl::glGetActiveUniformBlockiv)
#define glGetAttachedShaders (*fgtest::gl::glGetAttachedShaders)
#define glGetError (*fgtest::gl::glGetError)
#define glGetIntegeri_v (*fgtest::gl::glGetIntegeri_v)
#define glGetIntegerv (*fgtest::gl::glGetIntegerv)
#define glGetProgramInfoLog (*fgtest::gl::glGetProgramInfoLog)
#define glGetProgramiv (*fgtest::gl::glGetProgramiv)
#define glGetQueryObjectuiv (*fgtest::gl::glGetQueryObjectuiv)
#define glGetShaderInfoLog (*fgtest::gl::glGetShaderInfoLog)
#define glGetShaderiv (*fgtest::gl::glGetShaderiv)
#define glGetString (*fgtest::gl::glGetString)
#define glGetUniformLocation (*fgtest::gl::glGetUniformLocation)
#define glInvalidateFramebuffer (*fgtest::gl::glInvalidateFramebuffer)
#define glLinkProgram (*fgtest::gl::glLinkProgram)
#define glMapBufferRange (*fgtest::gl::glMapBufferRange)
#define glMemoryBarrier (*fgtest::gl::glMemoryBarrier)
#define glPixelStorei (*fgtest::gl::glPixelStorei)
#define glReadPixels (*fgtest::gl::glReadPixels)
#define glRenderbufferStorage (*fgtest::gl::glRenderbufferStorage)
#define glShaderSource (*fgtest::gl::glShaderSource)
#define glTexImage2D (*fgtest::gl::glTexImage2D)
#define glTexParameteri (*fgtest::gl::glTexParameteri)
#define glTexStorage2D (*fgtest::gl::glTexStorage2D)
#define glTexSubImage2D (*fgtest::gl::glTexSubImage2D)
#define glUniform1f (*fgtest::gl::glUniform1f)
#define glUniform1i (*fgtest::gl::glUniform1i)
#define glUniform2f (*fgtest::gl::glUniform2f)
#define glUniform2i (*fgtest::gl::glUniform2i)
#define glUniform3f (*fgtest::gl::glUniform3f)
#define glUniform4f (*fgtest::gl::glUniform4f)
#define glUniform4fv (*fgtest::gl::glUniform4fv)
#define glUnmapBuffer (*fgtest::gl::glUnmapBuffer)
#define glUseProgram (*fgtest::gl::glUseProgram)
#define glVertexAttribPointer (*fgtest::gl::glVertexAttribPointer)
#define glViewport (*fgtest::gl::glViewport)
#define glScissor (*fgtest::gl::glScissor)
#endif  // FGTEST_GL_LOADER_IMPL
#endif  // __cplusplus
