package com.yassernull.robiangameturbo

import android.graphics.Color
import android.graphics.HardwareRenderer
import android.graphics.Paint
import android.graphics.PixelFormat
import android.graphics.RenderNode
import android.media.ImageReader
import android.os.Build
import android.os.SystemClock
import androidx.test.filters.SdkSuppress
import com.yassernull.robiangameturbo.screen.WindowRaster
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Test
import top.niunaijun.blackbox.core.NativeCore

class HwuiScalingTest {
    @Test
    @SdkSuppress(minSdkVersion = Build.VERSION_CODES.Q)
    fun fitsWholeAndroidUiDrawingIntoReducedBuffer() {
        NativeCore.setVirtualScreen(64, 64, 0f)
        val reader = ImageReader.newInstance(128, 128, PixelFormat.RGBA_8888, 3)
        val renderer = HardwareRenderer()
        try {
            val node = RenderNode("full logical UI").apply { setPosition(0, 0, 128, 128) }
            val canvas = node.beginRecording(128, 128)
            val paint = Paint()
            for ((bounds, color) in listOf(
                floatArrayOf(0f, 0f, 64f, 64f) to Color.RED,
                floatArrayOf(64f, 0f, 128f, 64f) to Color.GREEN,
                floatArrayOf(0f, 64f, 64f, 128f) to Color.BLUE,
                floatArrayOf(64f, 64f, 128f, 128f) to Color.MAGENTA,
            )) {
                paint.color = color
                canvas.drawRect(bounds[0], bounds[1], bounds[2], bounds[3], paint)
            }
            node.endRecording()
            renderer.setSurface(reader.surface)
            renderer.setContentRoot(node)
            WindowRaster.scaleRoot(renderer, 128, 128, 64, 64)
            renderer.createRenderRequest().setWaitForPresent(true).syncAndDraw()
            var image = reader.acquireLatestImage()
            val deadline = SystemClock.uptimeMillis() + 2000
            while (image == null && SystemClock.uptimeMillis() < deadline) {
                SystemClock.sleep(2)
                image = reader.acquireLatestImage()
            }
            assertNotNull("HWUI produced a buffer", image)
            image!!.use { frame ->
                assertEquals(64, frame.width)
                assertEquals(64, frame.height)
                val plane = frame.planes[0]
                fun pixel(x: Int, y: Int): List<Int> {
                    val offset = y * plane.rowStride + x * plane.pixelStride
                    return (0..2).map { plane.buffer.get(offset + it).toInt() and 255 }
                }
                assertEquals(setOf(listOf(255, 0, 0), listOf(0, 0, 255)), setOf(pixel(4, 4), pixel(4, 59)))
                assertEquals(setOf(listOf(0, 255, 0), listOf(255, 0, 255)), setOf(pixel(59, 4), pixel(59, 59)))
            }
        } finally {
            renderer.setSurface(null)
            renderer.destroy()
            reader.close()
            NativeCore.setVirtualScreen(0, 0, 0f)
        }
    }
}
