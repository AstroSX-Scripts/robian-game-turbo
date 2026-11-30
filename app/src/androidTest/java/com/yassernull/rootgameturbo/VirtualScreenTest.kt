package com.yassernull.rootgameturbo

import android.content.Context
import android.content.res.Configuration
import android.graphics.Point
import android.os.Build
import android.util.DisplayMetrics
import android.view.WindowManager
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Test
import top.niunaijun.blackbox.core.VirtualScreen
import top.niunaijun.blackbox.fake.service.IDisplayManagerProxy

class VirtualScreenTest {
    @Test
    fun overridesResolutionRefreshRateAndDensityThroughPublicDisplayApis() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        var failure: Throwable? = null
        instrumentation.runOnMainSync {
            val context = instrumentation.targetContext
            val resources = context.resources
            val originalConfig = Configuration(resources.configuration)
            val originalMetrics = DisplayMetrics().apply { setTo(resources.displayMetrics) }
            val physicalSize = Point()
            (context.getSystemService(Context.WINDOW_SERVICE) as WindowManager).defaultDisplay.getRealSize(physicalSize)
            val expectedWidth = if (physicalSize.x > physicalSize.y) 1584 else 720
            val expectedHeight = if (physicalSize.x > physicalSize.y) 720 else 1584
            try {
                val proxy = IDisplayManagerProxy()
                proxy.injectHook()
                assertFalse("display proxy installed", proxy.isBadEnv)
                VirtualScreen.configure("720x1584", "30", "320", "1000x1000 30", false, 1)
                val globalClass = Class.forName("android.hardware.display.DisplayManagerGlobal")
                val global = globalClass.getMethod("getInstance").invoke(null)
                val info = globalClass.getMethod("getDisplayInfo", Int::class.javaPrimitiveType).invoke(global, 0)
                assertEquals("DisplayInfo refresh rate", 30f, info.javaClass.getMethod("getRefreshRate").invoke(info) as Float, 0.01f)
                VirtualScreen.applyResources(context)
                val manager = context.getSystemService(Context.WINDOW_SERVICE) as WindowManager
                val display = manager.defaultDisplay
                val size = Point()
                display.getRealSize(size)
                assertEquals("getRealSize width", expectedWidth, size.x)
                assertEquals("getRealSize height", expectedHeight, size.y)
                assertEquals("getRefreshRate", 30f, display.refreshRate, 0.01f)
                assertEquals("resource DPI", 320, resources.displayMetrics.densityDpi)
                if (Build.VERSION.SDK_INT >= 30) {
                    val bounds = manager.maximumWindowMetrics.bounds
                    assertEquals("maximumWindowMetrics width", expectedWidth, bounds.width())
                    assertEquals("maximumWindowMetrics height", expectedHeight, bounds.height())
                }
            } catch (error: Throwable) {
                failure = error
            } finally {
                VirtualScreen.configure("", "", "", "", false, 1)
                resources.updateConfiguration(originalConfig, originalMetrics)
            }
        }
        failure?.let { throw it }
    }
}
