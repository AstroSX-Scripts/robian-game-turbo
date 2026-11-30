package com.yassernull.rootgameturbo

import android.graphics.PixelFormat
import android.media.ImageReader
import android.opengl.EGL14
import android.opengl.EGLConfig
import android.opengl.GLES30
import android.os.SystemClock
import android.util.Log
import android.view.Surface
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test
import top.niunaijun.blackbox.core.NativeCore
import java.io.File

class VirtualMotionBlurTest {
    private external fun createVulkan(surface: Surface): Long
    private external fun drawVulkan(renderer: Long, offset: Int)
    private external fun destroyVulkan(renderer: Long)

    @Test
    fun disabledVulkanDeviceRendersOriginalFrame() {
        System.loadLibrary("virtual_blur_test")
        NativeCore.setVirtualScreen(0, 0, 0f)
        NativeCore.setVirtualMotionBlur(false)
        val reader = ImageReader.newInstance(128, 128, PixelFormat.RGBA_8888, 3)
        var renderer = 0L
        try {
            renderer = createVulkan(reader.surface)
            drawVulkan(renderer, 8)
            assertEquals(0, softened(pixels(reader)))
        } finally {
            if (renderer != 0L) destroyVulkan(renderer)
            reader.close()
        }
    }

    @Test
    fun vulkanBlursMovingFramesAndRetainsStaticAndDisabledFrames() {
        verifyVulkan(1)
    }

    @Test
    fun vulkanLowerHistoryResolutionRetainsFullOutput() {
        verifyVulkan(2)
    }

    private fun verifyVulkan(scale: Int) {
        System.loadLibrary("virtual_blur_test")
        NativeCore.setVirtualScreen(0, 0, 0f)
        NativeCore.setVirtualMotionBlurSettings(4f, 16.667f, scale, 150, 128, false, true)
        NativeCore.setVirtualMotionBlur(true)
        val reader = ImageReader.newInstance(128, 128, PixelFormat.RGBA_8888, 3)
        var renderer = 0L
        try {
            renderer = createVulkan(reader.surface)
            verifyFrames("Vulkan scale=$scale", reader) { drawVulkan(renderer, it) }
        } finally {
            if (renderer != 0L) destroyVulkan(renderer)
            reader.close()
            NativeCore.setVirtualMotionBlur(false)
            NativeCore.setVirtualMotionBlurSettings(4f, 16.667f, 1, 150, 128, false, false)
        }
    }

    @Test
    fun vulkanFrameGenerationCanBeEnabledAfterSwapchainCreation() {
        System.loadLibrary("virtual_blur_test")
        val cache = InstrumentationRegistry.getInstrumentation().targetContext.cacheDir
        val config = File.createTempFile("vulkan-framegen-", ".conf", cache)
        fun enable(value: Boolean) {
            config.writeText("SCREEN_FPS=30\nVIRTUAL_FRAMEGEN_X2=$value\nVIRTUAL_FRAMEGEN_LEVEL=2\nVIRTUAL_FRAMEGEN_BLEND=true\nVIRTUAL_MOTION_BLUR=false\n")
            NativeCore.setVirtualLiveConfig(config.absolutePath)
        }
        val reader = ImageReader.newInstance(128, 128, PixelFormat.RGBA_8888, 4)
        var renderer = 0L
        try {
            enable(false)
            NativeCore.setVirtualDisplayMaxRefreshRate(120f)
            renderer = createVulkan(reader.surface)
            drawVulkan(renderer, 8)
            val original = pixels(reader, next = true)
            assertEquals(0, softened(original))
            enable(true)
            drawVulkan(renderer, 0)
            assertEquals("first source frame seeds history", 0, softened(pixels(reader, next = true)))
            SystemClock.sleep(33)
            drawVulkan(renderer, 8)
            val midpoint = pixels(reader, next = true)
            assertTrue("inverted checkerboards must produce gray", midpoint.all { (it.toInt() and 255) in 126..129 })
            assertArrayEquals("real frame follows its midpoint", original, pixels(reader, next = true))
            enable(false)
            drawVulkan(renderer, 0)
            assertEquals("disabled output stays sharp", 0, softened(pixels(reader, next = true)))
        } finally {
            if (renderer != 0L) destroyVulkan(renderer)
            reader.close()
            enable(false)
            NativeCore.setVirtualLiveConfig("")
            NativeCore.setVirtualScreen(0, 0, 0f)
            NativeCore.setVirtualDisplayMaxRefreshRate(0f)
            config.delete()
        }
    }

    @Test
    fun openGlBlursMovingFramesAndPreservesCallerState() {
        verifyOpenGl(1)
    }

    @Test
    fun openGlLowerHistoryResolutionRetainsFullOutput() {
        verifyOpenGl(2)
    }

    private fun verifyOpenGl(scale: Int) {
        NativeCore.setVirtualScreen(0, 0, 0f)
        NativeCore.setVirtualMotionBlurSettings(4f, 16.667f, scale, 150, 128, false, true)
        NativeCore.setVirtualMotionBlur(true)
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
                        EGL14.EGL_RENDERABLE_TYPE, 0x40,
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
                intArrayOf(EGL14.EGL_CONTEXT_CLIENT_VERSION, 3, EGL14.EGL_NONE),
                0,
            )
            surface = EGL14.eglCreateWindowSurface(display, configs[0], reader.surface, intArrayOf(EGL14.EGL_NONE), 0)
            assertTrue(EGL14.eglMakeCurrent(display, surface, surface, context))
            val vertex = shader(
                GLES30.GL_VERTEX_SHADER,
                """
                #version 300 es
                void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);gl_Position=vec4(p*2.0-1.0,0,1);}
                """.trimIndent(),
            )
            val fragment = shader(
                GLES30.GL_FRAGMENT_SHADER,
                """
                #version 300 es
                precision highp float;uniform float offset;out vec4 color;
                void main(){float v=mod(floor((gl_FragCoord.x+offset)/8.0)+floor(gl_FragCoord.y/8.0),2.0);color=vec4(vec3(v),1);}
                """.trimIndent(),
            )
            val program = GLES30.glCreateProgram()
            GLES30.glAttachShader(program, vertex)
            GLES30.glAttachShader(program, fragment)
            GLES30.glLinkProgram(program)
            val okay = IntArray(1)
            GLES30.glGetProgramiv(program, GLES30.GL_LINK_STATUS, okay, 0)
            assertEquals(GLES30.glGetProgramInfoLog(program), 1, okay[0])
            GLES30.glUseProgram(program)
            val offset = GLES30.glGetUniformLocation(program, "offset")
            verifyFrames("OpenGL scale=$scale", reader) { shift ->
                GLES30.glViewport(0, 0, 128, 128)
                GLES30.glUniform1f(offset, shift.toFloat())
                GLES30.glDrawArrays(GLES30.GL_TRIANGLES, 0, 3)
                GLES30.glEnable(GLES30.GL_SCISSOR_TEST)
                GLES30.glScissor(4, 5, 100, 101)
                GLES30.glActiveTexture(GLES30.GL_TEXTURE3)
                assertTrue(EGL14.eglSwapBuffers(display, surface))
                val actual = IntArray(4)
                GLES30.glGetIntegerv(GLES30.GL_VIEWPORT, actual, 0)
                assertArrayEquals(intArrayOf(0, 0, 128, 128), actual)
                GLES30.glGetIntegerv(GLES30.GL_SCISSOR_BOX, actual, 0)
                assertArrayEquals(intArrayOf(4, 5, 100, 101), actual)
                assertTrue(GLES30.glIsEnabled(GLES30.GL_SCISSOR_TEST))
                GLES30.glGetIntegerv(GLES30.GL_CURRENT_PROGRAM, actual, 0)
                assertEquals(program, actual[0])
                GLES30.glGetIntegerv(GLES30.GL_ACTIVE_TEXTURE, actual, 0)
                assertEquals(GLES30.GL_TEXTURE3, actual[0])
                GLES30.glDisable(GLES30.GL_SCISSOR_TEST)
            }
            assertEquals("GL errors", GLES30.GL_NO_ERROR, GLES30.glGetError())
            GLES30.glDeleteProgram(program)
            GLES30.glDeleteShader(vertex)
            GLES30.glDeleteShader(fragment)
        } finally {
            EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT)
            if (surface != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(display, surface)
            if (context != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(display, context)
            EGL14.eglTerminate(display)
            reader.close()
            NativeCore.setVirtualMotionBlur(false)
            NativeCore.setVirtualMotionBlurSettings(4f, 16.667f, 1, 150, 128, false, false)
        }
    }

    private fun verifyFrames(api: String, reader: ImageReader, draw: (Int) -> Unit) {
        NativeCore.setVirtualMotionBlur(false)
        draw(8)
        val sharp = pixels(reader)
        assertEquals("$api disabled output is sharp", 0, softened(sharp))
        NativeCore.setVirtualMotionBlur(true)
        draw(0)
        pixels(reader)
        var maximumSoftened = 0
        repeat(4) {
            SystemClock.sleep(16)
            draw((it + 1) * 8)
            maximumSoftened = maxOf(maximumSoftened, softened(pixels(reader)))
        }
        assertTrue("$api moving output must contain softened pixels; actual=$maximumSoftened", maximumSoftened > 50)
        draw(32)
        assertEquals("$api static output stays sharp", 0, softened(pixels(reader)))
        NativeCore.setVirtualMotionBlur(false)
        draw(8)
        assertArrayEquals("$api disabling restores exact raw output", sharp, pixels(reader))
        Log.i("VirtualMotionBlurTest", "$api PASS: moving pixels changed=$maximumSoftened, static and disabled sharp")
    }

    private fun pixels(reader: ImageReader, next: Boolean = false): ByteArray {
        fun acquire() = if (next) reader.acquireNextImage() else reader.acquireLatestImage()
        var image = acquire()
        val deadline = SystemClock.uptimeMillis() + 5000
        while (image == null && SystemClock.uptimeMillis() < deadline) {
            SystemClock.sleep(2)
            image = acquire()
        }
        assertNotNull("produced image", image)
        return image!!.use { frame ->
            assertEquals("processing quality preserves output width", 128, frame.width)
            assertEquals("processing quality preserves output height", 128, frame.height)
            val plane = frame.planes[0]
            ByteArray(frame.width * frame.height).also { data ->
                for (y in 0 until frame.height) {
                    for (x in 0 until frame.width) {
                        data[y * frame.width + x] = plane.buffer.get(y * plane.rowStride + x * plane.pixelStride)
                    }
                }
            }
        }
    }

    private fun softened(pixels: ByteArray): Int = pixels.count { (it.toInt() and 255) in 2..253 }

    private fun shader(kind: Int, source: String): Int = GLES30.glCreateShader(kind).also {
        GLES30.glShaderSource(it, source)
        GLES30.glCompileShader(it)
        val okay = IntArray(1)
        GLES30.glGetShaderiv(it, GLES30.GL_COMPILE_STATUS, okay, 0)
        assertEquals(GLES30.glGetShaderInfoLog(it), 1, okay[0])
    }
}
