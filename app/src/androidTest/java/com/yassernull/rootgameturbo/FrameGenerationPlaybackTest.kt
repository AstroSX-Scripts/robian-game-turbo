package com.yassernull.rootgameturbo

import android.app.Activity
import android.opengl.EGL14
import android.opengl.EGLConfig
import android.opengl.GLES10
import android.opengl.GLES30
import android.os.ParcelFileDescriptor
import android.os.SystemClock
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.WindowManager
import androidx.compose.foundation.layout.size
import androidx.compose.ui.Modifier
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.test.platform.app.InstrumentationRegistry
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import top.niunaijun.blackbox.core.NativeCore
import java.io.File
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicReference

/** Exercise the real hooked EGL -> native copy/flow -> SurfaceControl path. */
class FrameGenerationPlaybackTest {
    @get:Rule val compose = createComposeRule()

    @Test
    fun nativeAndGeneratedPlaybackKeepsOneBoundedTimeline() = verifyPlayback(3)

    @Test
    fun gles1SourceUsesIsolatedCaptureAndDisplaysGeneratedFrames() = verifyPlayback(1)

    private fun verifyPlayback(clientVersion: Int) {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val config = File.createTempFile("frame-playback-", ".conf", instrumentation.targetContext.cacheDir)
        val stop = AtomicBoolean(false)
        val frames = AtomicInteger()
        val dimensions = AtomicReference("")
        val error = AtomicReference<Throwable?>()
        var renderer: Thread? = null
        fun level(value: Int, fps: Int = 30) {
            config.writeText("GAME_FPS=$fps\nSCREEN_FPS=120\nVIRTUAL_FRAMEGEN_X2=true\nVIRTUAL_FRAMEGEN_LEVEL=$value\nVIRTUAL_MOTION_BLUR=false\n")
            NativeCore.setVirtualLiveConfig(config.absolutePath)
        }
        try {
            NativeCore.setVirtualScreen(0, 0, 0f)
            NativeCore.setVirtualDisplayMaxRefreshRate(120f)
            level(2)
            compose.setContent {
                AndroidView(
                    modifier = Modifier.size(96.dp),
                    factory = { context ->
                        (context as? Activity)?.window?.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                        SurfaceView(context).apply {
                            holder.addCallback(object : SurfaceHolder.Callback {
                                override fun surfaceCreated(holder: SurfaceHolder) {
                                    renderer = Thread {
                                        val d = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY)
                                        var c = EGL14.EGL_NO_CONTEXT
                                        var s = EGL14.EGL_NO_SURFACE
                                        try {
                                            check(EGL14.eglInitialize(d, null, 0, null, 0))
                                            val configs = arrayOfNulls<EGLConfig>(1)
                                            val count = IntArray(1)
                                            check(EGL14.eglChooseConfig(d, intArrayOf(EGL14.EGL_RENDERABLE_TYPE, if (clientVersion == 1) 0x01 else 0x40, EGL14.EGL_SURFACE_TYPE, EGL14.EGL_WINDOW_BIT, EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8, EGL14.EGL_BLUE_SIZE, 8, EGL14.EGL_ALPHA_SIZE, 8, EGL14.EGL_NONE), 0, configs, 0, 1, count, 0))
                                            c = EGL14.eglCreateContext(d, configs[0], EGL14.EGL_NO_CONTEXT, intArrayOf(EGL14.EGL_CONTEXT_CLIENT_VERSION, clientVersion, EGL14.EGL_NONE), 0)
                                            s = EGL14.eglCreateWindowSurface(d, configs[0], holder.surface, intArrayOf(EGL14.EGL_NONE), 0)
                                            check(EGL14.eglMakeCurrent(d, s, s, c))
                                            val w = IntArray(1)
                                            val h = IntArray(1)
                                            EGL14.eglQuerySurface(d, s, EGL14.EGL_WIDTH, w, 0)
                                            EGL14.eglQuerySurface(d, s, EGL14.EGL_HEIGHT, h, 0)
                                            dimensions.set("${w[0]}x${h[0]}")
                                            while (!stop.get()) {
                                                if (clientVersion == 1) {
                                                    GLES10.glDisable(GLES10.GL_SCISSOR_TEST)
                                                    GLES10.glClearColor(0.05f, 0.05f, 0.05f, 1f)
                                                    GLES10.glClear(GLES10.GL_COLOR_BUFFER_BIT)
                                                    GLES10.glEnable(GLES10.GL_SCISSOR_TEST)
                                                    GLES10.glScissor((frames.get() * 3) % (w[0] - 32), h[0] / 2, 32, 32)
                                                    GLES10.glClearColor(0.2f, 0.9f, 0.5f, 1f)
                                                    GLES10.glClear(GLES10.GL_COLOR_BUFFER_BIT)
                                                } else {
                                                    GLES30.glDisable(GLES30.GL_SCISSOR_TEST)
                                                    GLES30.glClearColor(0.05f, 0.05f, 0.05f, 1f)
                                                    GLES30.glClear(GLES30.GL_COLOR_BUFFER_BIT)
                                                    GLES30.glEnable(GLES30.GL_SCISSOR_TEST)
                                                    GLES30.glScissor((frames.get() * 3) % (w[0] - 32), h[0] / 2, 32, 32)
                                                    GLES30.glClearColor(0.2f, 0.9f, 0.5f, 1f)
                                                    GLES30.glClear(GLES30.GL_COLOR_BUFFER_BIT)
                                                }
                                                check(EGL14.eglSwapBuffers(d, s)) { "eglSwapBuffers error=0x${EGL14.eglGetError().toString(16)} frames=${frames.get()} stopped=${stop.get()}" }
                                                frames.incrementAndGet()
                                            }
                                        } catch (failure: Throwable) {
                                            error.set(failure)
                                        } finally {
                                            EGL14.eglMakeCurrent(d, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT)
                                            if (s != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(d, s)
                                            if (c != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(d, c)
                                        }
                                    }.apply { start() }
                                }
                                override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {}
                                override fun surfaceDestroyed(holder: SurfaceHolder) {
                                    stop.set(true)
                                }
                            })
                        }
                    },
                )
            }
            fun awaitFrames(target: Int) {
                val until = SystemClock.elapsedRealtime() + 15_000
                while (frames.get() < target && error.get() == null && SystemClock.elapsedRealtime() < until) SystemClock.sleep(50)
                error.get()?.let { throw AssertionError("renderer failed", it) }
                assertTrue("source renderer did not advance", frames.get() >= target)
            }
            awaitFrames(150)
            if (clientVersion >= 3) {
                level(4)
                awaitFrames(330)
                level(16, 5)
                awaitFrames(355)
            }
            val command = "logcat -d --pid=${android.os.Process.myPid()} -s VirtualFrameGenDirect:I VirtualFrameGenPipeline:I VirtualFrameGenCadence:I"
            val log = ParcelFileDescriptor.AutoCloseInputStream(instrumentation.uiAutomation.executeShellCommand(command)).bufferedReader().use { it.readText() }
            fun field(line: String, name: String): Double = Regex("(?:^| )$name=([0-9.]+)").find(line)?.groupValues?.get(1)?.toDouble() ?: -1.0
            if (clientVersion == 1) {
                val legacy = log.lineSequence().lastOrNull { it.contains("GLES 1 source using isolated EGLImage capture pipeline=") }
                val id = legacy?.substringAfter("pipeline=")
                assertTrue("GLES 1 isolated capture never started: $log", !id.isNullOrBlank())
                val display = log.lineSequence().filter { it.contains("VirtualFrameGenCadence") && it.contains("pipeline=$id ") }
                assertTrue(
                    "GLES 1 never displayed synthetic frames: $log",
                    display.any { field(it, "nativeDisplayedFPS") > 20 && field(it, "syntheticDisplayedFPS") > 5 },
                )
                return
            }
            val allDirect = log.lineSequence().filter { it.contains("size=${dimensions.get()}") }.toList()
            val direct = allDirect.filter { field(it, "sourceHookFPS") > 25 }
            assertTrue("direct playback not active: $log", direct.isNotEmpty())
            for (factor in listOf(2, 4)) {
                val samples = direct.filter { it.contains(" x$factor ") }.takeLast(2)
                assertTrue("missing x$factor samples: $log", samples.size == 2)
                for (sample in samples) {
                    val native = field(sample, "sourceHookFPS")
                    val target = minOf(native * factor, field(sample, "physicalRefresh"))
                    assertTrue("submission cadence below native: $sample", field(sample, "submittedFPS") >= native * 0.95)
                    assertTrue("steady output below target: $sample", field(sample, "submittedFPS") >= target * 0.80)
                    assertTrue("displayed cadence below target: $sample", field(sample, "surfacePresentedFPS") >= target * 0.80)
                }
            }
            val slow = allDirect.filter { it.contains(" x16 ") && field(it, "sourceHookFPS") > 3 }.takeLast(2)
            assertTrue("missing 5 FPS x16 playback: $log", slow.size == 2)
            for (sample in slow) {
                val target = minOf(field(sample, "sourceHookFPS") * 16, field(sample, "physicalRefresh"))
                assertTrue("slow-source interpolation lost phases: $sample", field(sample, "submittedFPS") >= target * 0.75)
                assertTrue("slow-source display lost phases: $sample", field(sample, "surfacePresentedFPS") >= target * 0.75)
            }
            val id = Regex("pipeline=([^ ]+)").find(direct.last())!!.groupValues[1]
            val pipeline = log.lineSequence().filter { it.contains("VirtualFrameGenPipeline") && it.contains("pipeline=$id ") }.toList()
            assertTrue(pipeline.isNotEmpty())
            for (sample in pipeline) {
                assertTrue("delay grew: $sample", (field(sample, "playbackDelayMs") in 159.0..161.0 || field(sample, "playbackDelayMs") in 279.0..300.0))
                assertTrue("unexpected layer bypass: $sample", field(sample, "layerNativeBypass") == 0.0)
                assertTrue("timeline invalidated: $sample", field(sample, "timelineReanchors") == 0.0)
                assertTrue("capture backlog: $sample", field(sample, "captureQueueHigh") <= 4)
                // A 160 ms window at 120 Hz contains 20 frames, plus two release slots.
                assertTrue("prepared backlog: $sample", field(sample, "preparedHigh") <= 22)
            }
        } finally {
            stop.set(true)
            renderer?.join(5000)
            config.writeText("VIRTUAL_FRAMEGEN_X2=false\nGAME_FPS=0\nSCREEN_FPS=0\n")
            NativeCore.setVirtualLiveConfig(config.absolutePath)
            NativeCore.setVirtualLiveConfig("")
            NativeCore.setVirtualDisplayMaxRefreshRate(0f)
            NativeCore.setVirtualScreen(0, 0, 0f)
            config.delete()
        }
    }
}
