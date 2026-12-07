#pragma once
// Force-included into the Magisk build (RGT_RUNTIME_GL). The module library
// must not depend on libEGL/libGLESv3 at load time: the Zygisk companion, a
// root process without graphics, loads the same library and fails to start
// when those dependencies cannot be resolved there. Every EGL/GLES call the
// engine makes goes through a pointer that GlRuntime.cpp fills in the game
// process (rgt::engine::loadGraphicsLibraries). `name` expands to `(*pointer)`,
// so calls, casts and decltype(&name) keep working unchanged.
#ifdef __cplusplus
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <GLES3/gl3.h>
#include <GLES3/gl31.h>

namespace rgt::gl {
#define RGT_GL_FUNCTION(name) extern decltype(&::name) name;
#include "GlFunctions.inc"
#undef RGT_GL_FUNCTION
}  // namespace rgt::gl

#ifndef RGT_GL_RUNTIME_IMPL
#define eglBindAPI (*rgt::gl::eglBindAPI)
#define eglChooseConfig (*rgt::gl::eglChooseConfig)
#define eglCreateContext (*rgt::gl::eglCreateContext)
#define eglCreateWindowSurface (*rgt::gl::eglCreateWindowSurface)
#define eglDestroyContext (*rgt::gl::eglDestroyContext)
#define eglDestroySurface (*rgt::gl::eglDestroySurface)
#define eglGetConfigAttrib (*rgt::gl::eglGetConfigAttrib)
#define eglGetCurrentContext (*rgt::gl::eglGetCurrentContext)
#define eglGetCurrentDisplay (*rgt::gl::eglGetCurrentDisplay)
#define eglGetCurrentSurface (*rgt::gl::eglGetCurrentSurface)
#define eglGetDisplay (*rgt::gl::eglGetDisplay)
#define eglGetError (*rgt::gl::eglGetError)
#define eglGetProcAddress (*rgt::gl::eglGetProcAddress)
#define eglInitialize (*rgt::gl::eglInitialize)
#define eglMakeCurrent (*rgt::gl::eglMakeCurrent)
#define eglQueryContext (*rgt::gl::eglQueryContext)
#define eglQueryString (*rgt::gl::eglQueryString)
#define eglQuerySurface (*rgt::gl::eglQuerySurface)
#define eglReleaseThread (*rgt::gl::eglReleaseThread)
#define eglSurfaceAttrib (*rgt::gl::eglSurfaceAttrib)
#define eglSwapBuffers (*rgt::gl::eglSwapBuffers)
#define eglSwapInterval (*rgt::gl::eglSwapInterval)
#define glActiveTexture (*rgt::gl::glActiveTexture)
#define glAttachShader (*rgt::gl::glAttachShader)
#define glBindAttribLocation (*rgt::gl::glBindAttribLocation)
#define glBindBuffer (*rgt::gl::glBindBuffer)
#define glBindBufferBase (*rgt::gl::glBindBufferBase)
#define glBindFramebuffer (*rgt::gl::glBindFramebuffer)
#define glBindImageTexture (*rgt::gl::glBindImageTexture)
#define glBindRenderbuffer (*rgt::gl::glBindRenderbuffer)
#define glBindSampler (*rgt::gl::glBindSampler)
#define glBindTexture (*rgt::gl::glBindTexture)
#define glBindVertexArray (*rgt::gl::glBindVertexArray)
#define glBlitFramebuffer (*rgt::gl::glBlitFramebuffer)
#define glBufferData (*rgt::gl::glBufferData)
#define glCheckFramebufferStatus (*rgt::gl::glCheckFramebufferStatus)
#define glClearBufferfi (*rgt::gl::glClearBufferfi)
#define glClearBufferfv (*rgt::gl::glClearBufferfv)
#define glClearBufferiv (*rgt::gl::glClearBufferiv)
#define glColorMask (*rgt::gl::glColorMask)
#define glCompileShader (*rgt::gl::glCompileShader)
#define glCopyTexSubImage2D (*rgt::gl::glCopyTexSubImage2D)
#define glCreateProgram (*rgt::gl::glCreateProgram)
#define glCreateShader (*rgt::gl::glCreateShader)
#define glDeleteBuffers (*rgt::gl::glDeleteBuffers)
#define glDeleteFramebuffers (*rgt::gl::glDeleteFramebuffers)
#define glDeleteProgram (*rgt::gl::glDeleteProgram)
#define glDeleteRenderbuffers (*rgt::gl::glDeleteRenderbuffers)
#define glDeleteShader (*rgt::gl::glDeleteShader)
#define glDeleteTextures (*rgt::gl::glDeleteTextures)
#define glDeleteVertexArrays (*rgt::gl::glDeleteVertexArrays)
#define glDepthMask (*rgt::gl::glDepthMask)
#define glDisable (*rgt::gl::glDisable)
#define glDispatchCompute (*rgt::gl::glDispatchCompute)
#define glDrawArrays (*rgt::gl::glDrawArrays)
#define glDrawBuffers (*rgt::gl::glDrawBuffers)
#define glEnable (*rgt::gl::glEnable)
#define glEnableVertexAttribArray (*rgt::gl::glEnableVertexAttribArray)
#define glFinish (*rgt::gl::glFinish)
#define glFlush (*rgt::gl::glFlush)
#define glFramebufferRenderbuffer (*rgt::gl::glFramebufferRenderbuffer)
#define glFramebufferTexture2D (*rgt::gl::glFramebufferTexture2D)
#define glGenBuffers (*rgt::gl::glGenBuffers)
#define glGenFramebuffers (*rgt::gl::glGenFramebuffers)
#define glGenRenderbuffers (*rgt::gl::glGenRenderbuffers)
#define glGenTextures (*rgt::gl::glGenTextures)
#define glGenVertexArrays (*rgt::gl::glGenVertexArrays)
#define glGetBooleanv (*rgt::gl::glGetBooleanv)
#define glGetError (*rgt::gl::glGetError)
#define glGetFramebufferAttachmentParameteriv (*rgt::gl::glGetFramebufferAttachmentParameteriv)
#define glGetIntegerv (*rgt::gl::glGetIntegerv)
#define glGetProgramInfoLog (*rgt::gl::glGetProgramInfoLog)
#define glGetProgramiv (*rgt::gl::glGetProgramiv)
#define glGetQueryiv (*rgt::gl::glGetQueryiv)
#define glGetRenderbufferParameteriv (*rgt::gl::glGetRenderbufferParameteriv)
#define glGetShaderInfoLog (*rgt::gl::glGetShaderInfoLog)
#define glGetShaderiv (*rgt::gl::glGetShaderiv)
#define glGetString (*rgt::gl::glGetString)
#define glGetUniformLocation (*rgt::gl::glGetUniformLocation)
#define glInvalidateFramebuffer (*rgt::gl::glInvalidateFramebuffer)
#define glIsEnabled (*rgt::gl::glIsEnabled)
#define glLinkProgram (*rgt::gl::glLinkProgram)
#define glMemoryBarrier (*rgt::gl::glMemoryBarrier)
#define glPauseTransformFeedback (*rgt::gl::glPauseTransformFeedback)
#define glReadBuffer (*rgt::gl::glReadBuffer)
#define glRenderbufferStorage (*rgt::gl::glRenderbufferStorage)
#define glResumeTransformFeedback (*rgt::gl::glResumeTransformFeedback)
#define glShaderSource (*rgt::gl::glShaderSource)
#define glStencilMask (*rgt::gl::glStencilMask)
#define glTexImage2D (*rgt::gl::glTexImage2D)
#define glTexParameteri (*rgt::gl::glTexParameteri)
#define glTexStorage2D (*rgt::gl::glTexStorage2D)
#define glUniform1f (*rgt::gl::glUniform1f)
#define glUniform1i (*rgt::gl::glUniform1i)
#define glUniform2f (*rgt::gl::glUniform2f)
#define glUniform2i (*rgt::gl::glUniform2i)
#define glUniform3f (*rgt::gl::glUniform3f)
#define glUniform4f (*rgt::gl::glUniform4f)
#define glUseProgram (*rgt::gl::glUseProgram)
#define glVertexAttribPointer (*rgt::gl::glVertexAttribPointer)
#define glViewport (*rgt::gl::glViewport)
#endif  // RGT_GL_RUNTIME_IMPL
#endif  // __cplusplus
