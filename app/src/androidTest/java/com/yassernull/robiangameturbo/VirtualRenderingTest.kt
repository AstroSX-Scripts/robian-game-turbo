package com.yassernull.robiangameturbo

import android.graphics.PixelFormat
import android.media.ImageReader
import android.opengl.EGL14
import android.opengl.EGLConfig
import android.opengl.GLES20
import android.os.SystemClock
import android.util.Log
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test
import top.niunaijun.blackbox.core.NativeCore

class VirtualRenderingTest {
    @Test
    fun resizesActualOutputBuffersAndLimitsPresentationRate() {
        // ImageReader measures the produced buffer, independently of Display/Resources spoofing.
        NativeCore.setVirtualScreen(1, 1, 30f)
        NativeCore.setVirtualGpuConfig(arrayOf("GPU_NAME"), arrayOf("Rendering test GPU"))
        val reader = ImageReader.newInstance(128, 128, PixelFormat.RGBA_8888, 3)
        val display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY)
        var context = EGL14.EGL_NO_CONTEXT
        var surface = EGL14.EGL_NO_SURFACE
        try {
            val versions = IntArray(2)
            assertTrue(EGL14.eglInitialize(display, versions, 0, versions, 1))
            val configs = arrayOfNulls<EGLConfig>(1)
            val count = IntArray(1)
            assertTrue(
                EGL14.eglChooseConfig(
                    display,
                    intArrayOf(
                        EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT,
                        EGL14.EGL_SURFACE_TYPE, EGL14.EGL_WINDOW_BIT,
                        EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8,
                        EGL14.EGL_BLUE_SIZE, 8, EGL14.EGL_ALPHA_SIZE, 8,
                        EGL14.EGL_NONE,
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
            assertTrue(context != EGL14.EGL_NO_CONTEXT)
            surface = EGL14.eglCreateWindowSurface(
                display,
                configs[0],
                reader.surface,
                intArrayOf(EGL14.EGL_NONE),
                0,
            )
            assertTrue(surface != EGL14.EGL_NO_SURFACE)
            assertTrue(EGL14.eglMakeCurrent(display, surface, surface, context))
            assertEquals("GPU spoof and render hooks coexist", "Rendering test GPU", GLES20.glGetString(GLES20.GL_RENDERER))
            val size = IntArray(1)
            assertTrue(EGL14.eglQuerySurface(display, surface, EGL14.EGL_WIDTH, size, 0))
            assertEquals("actual EGL buffer width", 1, size[0])
            assertTrue(EGL14.eglQuerySurface(display, surface, EGL14.EGL_HEIGHT, size, 0))
            assertEquals("actual EGL buffer height", 1, size[0])
            val started = System.nanoTime()
            repeat(10) {
                GLES20.glViewport(0, 0, 1, 1)
                GLES20.glClearColor(1f, 0f, 0f, 1f)
                GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT)
                assertTrue(EGL14.eglSwapBuffers(display, surface))
                var image = reader.acquireLatestImage()
                val deadline = SystemClock.uptimeMillis() + 1000
                while (image == null && SystemClock.uptimeMillis() < deadline) {
                    SystemClock.sleep(2)
                    image = reader.acquireLatestImage()
                }
                assertNotNull("real output buffer received", image)
                image!!.use { frame ->
                    assertEquals("produced image width", 1, frame.width)
                    assertEquals("produced image height", 1, frame.height)
                    val pixel = frame.planes[0].buffer
                    assertEquals("rendered red pixel", 255, pixel.get(0).toInt() and 255)
                    assertEquals("rendered green pixel", 0, pixel.get(1).toInt() and 255)
                }
            }
            val elapsed = System.nanoTime() - started
            assertTrue("ten presents at 30 FPS must take at least 300ms; actual=$elapsed ns", elapsed >= 300_000_000L)
            Log.i("VirtualRenderTest", "Verified actual 1x1 output; 10 frames in ${elapsed / 1_000_000}ms")
        } finally {
            EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT)
            if (surface != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(display, surface)
            if (context != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(display, context)
            EGL14.eglTerminate(display)
            reader.close()
            NativeCore.setVirtualScreen(0, 0, 0f)
        }
    }
}
