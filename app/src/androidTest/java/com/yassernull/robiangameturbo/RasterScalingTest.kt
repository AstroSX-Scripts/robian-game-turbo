package com.yassernull.robiangameturbo

import android.graphics.PixelFormat
import android.media.ImageReader
import android.opengl.EGL14
import android.opengl.EGLConfig
import android.opengl.GLES20.GL_COLOR_ATTACHMENT0
import android.opengl.GLES20.GL_COLOR_BUFFER_BIT
import android.opengl.GLES20.GL_COMPILE_STATUS
import android.opengl.GLES20.GL_FLOAT
import android.opengl.GLES20.GL_FRAGMENT_SHADER
import android.opengl.GLES20.GL_FRAMEBUFFER
import android.opengl.GLES20.GL_FRAMEBUFFER_COMPLETE
import android.opengl.GLES20.GL_LINK_STATUS
import android.opengl.GLES20.GL_NO_ERROR
import android.opengl.GLES20.GL_RGBA
import android.opengl.GLES20.GL_SCISSOR_BOX
import android.opengl.GLES20.GL_SCISSOR_TEST
import android.opengl.GLES20.GL_TEXTURE_2D
import android.opengl.GLES20.GL_TRIANGLE_STRIP
import android.opengl.GLES20.GL_TRUE
import android.opengl.GLES20.GL_UNSIGNED_BYTE
import android.opengl.GLES20.GL_VERTEX_SHADER
import android.opengl.GLES20.GL_VIEWPORT
import android.opengl.GLES20.glAttachShader
import android.opengl.GLES20.glBindFramebuffer
import android.opengl.GLES20.glBindTexture
import android.opengl.GLES20.glCheckFramebufferStatus
import android.opengl.GLES20.glClear
import android.opengl.GLES20.glClearColor
import android.opengl.GLES20.glCompileShader
import android.opengl.GLES20.glCreateProgram
import android.opengl.GLES20.glCreateShader
import android.opengl.GLES20.glDeleteFramebuffers
import android.opengl.GLES20.glDeleteProgram
import android.opengl.GLES20.glDeleteShader
import android.opengl.GLES20.glDeleteTextures
import android.opengl.GLES20.glDrawArrays
import android.opengl.GLES20.glEnable
import android.opengl.GLES20.glEnableVertexAttribArray
import android.opengl.GLES20.glFramebufferTexture2D
import android.opengl.GLES20.glGenFramebuffers
import android.opengl.GLES20.glGenTextures
import android.opengl.GLES20.glGetAttribLocation
import android.opengl.GLES20.glGetError
import android.opengl.GLES20.glGetIntegerv
import android.opengl.GLES20.glGetProgramInfoLog
import android.opengl.GLES20.glGetProgramiv
import android.opengl.GLES20.glGetShaderInfoLog
import android.opengl.GLES20.glGetShaderiv
import android.opengl.GLES20.glLinkProgram
import android.opengl.GLES20.glScissor
import android.opengl.GLES20.glShaderSource
import android.opengl.GLES20.glTexImage2D
import android.opengl.GLES20.glUseProgram
import android.opengl.GLES20.glVertexAttribPointer
import android.opengl.GLES20.glViewport
import android.os.SystemClock
import android.util.Log
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test
import top.niunaijun.blackbox.core.NativeCore
import java.nio.ByteBuffer
import java.nio.ByteOrder

class RasterScalingTest {
    @Test
    fun preservesWholeSceneScissorsAndOffscreenFramebuffers() {
        NativeCore.setVirtualScreen(64, 64, 0f)
        val reader = ImageReader.newInstance(128, 128, PixelFormat.RGBA_8888, 3)
        val display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY)
        var context = EGL14.EGL_NO_CONTEXT
        var surface = EGL14.EGL_NO_SURFACE
        try {
            val version = IntArray(2)
            assertTrue(EGL14.eglInitialize(display, version, 0, version, 1))
            val configs = arrayOfNulls<EGLConfig>(1)
            val count = IntArray(1)
            assertTrue(
                EGL14.eglChooseConfig(
                    display,
                    intArrayOf(
                        EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT,
                        EGL14.EGL_SURFACE_TYPE, EGL14.EGL_WINDOW_BIT,
                        EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8,
                        EGL14.EGL_BLUE_SIZE, 8, EGL14.EGL_ALPHA_SIZE, 8, EGL14.EGL_NONE,
                    ),
                    0,
                    configs,
                    0,
                    1,
                    count,
                    0,
                ),
            )
            assertTrue(count[0] > 0)
            context = EGL14.eglCreateContext(
                display,
                configs[0],
                EGL14.EGL_NO_CONTEXT,
                intArrayOf(EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE),
                0,
            )
            surface = EGL14.eglCreateWindowSurface(display, configs[0], reader.surface, intArrayOf(EGL14.EGL_NONE), 0)
            assertTrue(EGL14.eglMakeCurrent(display, surface, surface, context))
            val program = glCreateProgram()
            val vertex = shader(
                GL_VERTEX_SHADER,
                """
                attribute vec2 position; varying vec2 uv;
                void main() { uv = (position + 1.0) * 0.5; gl_Position = vec4(position, 0.0, 1.0); }
                """.trimIndent(),
            )
            val fragment = shader(
                GL_FRAGMENT_SHADER,
                """
                precision mediump float; varying vec2 uv;
                void main() {
                    if (uv.y < 0.5) gl_FragColor = uv.x < 0.5 ? vec4(1,0,0,1) : vec4(0,1,0,1);
                    else gl_FragColor = uv.x < 0.5 ? vec4(0,0,1,1) : vec4(1,1,0,1);
                }
                """.trimIndent(),
            )
            glAttachShader(program, vertex)
            glAttachShader(program, fragment)
            glLinkProgram(program)
            val status = IntArray(1)
            glGetProgramiv(program, GL_LINK_STATUS, status, 0)
            assertEquals(glGetProgramInfoLog(program), GL_TRUE, status[0])
            glUseProgram(program)
            val vertices = ByteBuffer.allocateDirect(8 * 4).order(ByteOrder.nativeOrder()).asFloatBuffer()
                .put(floatArrayOf(-1f, -1f, 1f, -1f, -1f, 1f, 1f, 1f)).apply { position(0) }
            val attribute = glGetAttribLocation(program, "position")
            glEnableVertexAttribArray(attribute)
            glVertexAttribPointer(attribute, 2, GL_FLOAT, false, 0, vertices)

            // The renderer keeps its original 128x128 coordinates. The entire scene must fit 64x64.
            glViewport(0, 0, 128, 128)
            val actualViewport = IntArray(4)
            glGetIntegerv(GL_VIEWPORT, actualViewport, 0)
            assertArrayEquals("actual window viewport", intArrayOf(0, 0, 64, 64), actualViewport)
            glEnable(GL_SCISSOR_TEST)
            glScissor(0, 0, 128, 128)
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4)
            glScissor(64, 64, 64, 64)
            glClearColor(1f, 0f, 1f, 1f)
            glClear(GL_COLOR_BUFFER_BIT)
            assertEquals("GL draw errors", GL_NO_ERROR, glGetError())
            assertTrue(EGL14.eglSwapBuffers(display, surface))
            var image = reader.acquireLatestImage()
            val deadline = SystemClock.uptimeMillis() + 1000
            while (image == null && SystemClock.uptimeMillis() < deadline) {
                SystemClock.sleep(2)
                image = reader.acquireLatestImage()
            }
            assertNotNull(image)
            image!!.use { frame ->
                assertEquals(64, frame.width)
                assertEquals(64, frame.height)
                val plane = frame.planes[0]
                fun pixel(x: Int, y: Int): List<Int> {
                    val offset = y * plane.rowStride + x * plane.pixelStride
                    return (0..2).map { plane.buffer.get(offset + it).toInt() and 255 }
                }
                // Buffer row order may be flipped; verify both complete columns, independent of Y.
                assertEquals(setOf(listOf(255, 0, 0), listOf(0, 0, 255)), setOf(pixel(4, 4), pixel(4, 59)))
                assertEquals(setOf(listOf(0, 255, 0), listOf(255, 0, 255)), setOf(pixel(59, 4), pixel(59, 59)))
            }

            // Internal processing targets must retain their original dimensions and coordinates.
            val texture = IntArray(1)
            val framebuffer = IntArray(1)
            glGenTextures(1, texture, 0)
            glBindTexture(GL_TEXTURE_2D, texture[0])
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, null)
            glGenFramebuffers(1, framebuffer, 0)
            glBindFramebuffer(GL_FRAMEBUFFER, framebuffer[0])
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture[0], 0)
            assertEquals(GL_FRAMEBUFFER_COMPLETE, glCheckFramebufferStatus(GL_FRAMEBUFFER))
            glViewport(0, 0, 8, 8)
            glScissor(4, 4, 4, 4)
            val rectangle = IntArray(4)
            glGetIntegerv(GL_VIEWPORT, rectangle, 0)
            assertArrayEquals(intArrayOf(0, 0, 8, 8), rectangle)
            glGetIntegerv(GL_SCISSOR_BOX, rectangle, 0)
            assertArrayEquals(intArrayOf(4, 4, 4, 4), rectangle)
            glBindFramebuffer(GL_FRAMEBUFFER, 0)
            glViewport(0, 0, 64, 64)
            glScissor(32, 32, 32, 32)
            glGetIntegerv(GL_VIEWPORT, rectangle, 0)
            assertArrayEquals(intArrayOf(0, 0, 64, 64), rectangle)
            glGetIntegerv(GL_SCISSOR_BOX, rectangle, 0)
            assertArrayEquals(intArrayOf(32, 32, 32, 32), rectangle)
            glDeleteFramebuffers(1, framebuffer, 0)
            glDeleteTextures(1, texture, 0)
            glDeleteProgram(program)
            glDeleteShader(vertex)
            glDeleteShader(fragment)
            assertEquals("cleanup GL errors", GL_NO_ERROR, glGetError())
            Log.i("RasterScalingTest", "PASS: four full-scene corners, scaled scissor, unchanged offscreen FBO and native-size viewport")
        } finally {
            EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT)
            if (surface != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(display, surface)
            if (context != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(display, context)
            EGL14.eglTerminate(display)
            reader.close()
            NativeCore.setVirtualScreen(0, 0, 0f)
        }
    }

    private fun shader(type: Int, source: String): Int = glCreateShader(type).also {
        glShaderSource(it, source)
        glCompileShader(it)
        val status = IntArray(1)
        glGetShaderiv(it, GL_COMPILE_STATUS, status, 0)
        assertEquals(glGetShaderInfoLog(it), GL_TRUE, status[0])
    }
}
