package com.yassernull.rootgameturbo

import android.app.Activity
import android.content.ContextWrapper
import android.opengl.EGL14
import android.opengl.EGLConfig
import android.opengl.GLES30
import android.os.Build
import android.os.ParcelFileDescriptor
import android.os.SystemClock
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.WindowManager
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.ui.Modifier
import androidx.compose.ui.test.junit4.createComposeRule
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
class FrameGenerationSourceThroughputTest {
    @get:Rule val compose = createComposeRule()

    @Test
    fun fullSurfaceSourceKeepsItsNativeThroughput() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val config = File.createTempFile("frame-playback-", ".conf", instrumentation.targetContext.cacheDir)
        val stop = AtomicBoolean(false)
        val frames = AtomicInteger()
        val dimensions = AtomicReference("")
        val error = AtomicReference<Throwable?>()
        var renderer: Thread? = null
        fun level(value: Int, fps: Int = 60) {
            config.writeText("GAME_FPS=$fps\nSCREEN_FPS=120\nVIRTUAL_FRAMEGEN_X2=${value > 1}\nVIRTUAL_FRAMEGEN_LEVEL=$value\nVIRTUAL_FRAMEGEN_ALGORITHM=1\nVIRTUAL_MOTION_BLUR=false\n")
            NativeCore.setVirtualLiveConfig(config.absolutePath)
        }
        fun shell(command: String): String = ParcelFileDescriptor.AutoCloseInputStream(instrumentation.uiAutomation.executeShellCommand(command)).bufferedReader().use { it.readText() }
        val oldMode = shell("getprop debug.rgt.fg.shared_capture").trim()
        try {
            NativeCore.setVirtualScreen(0, 0, 0f)
            NativeCore.setVirtualDisplayMaxRefreshRate(120f)
            level(0)
            compose.setContent {
                AndroidView(
                    modifier = Modifier.fillMaxSize(),
                    factory = { context ->
                        generateSequence(context) { (it as? ContextWrapper)?.baseContext }.filterIsInstance<Activity>().firstOrNull()?.apply {
                            window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                            if (Build.VERSION.SDK_INT >= 27) {
                                setShowWhenLocked(true)
                                setTurnScreenOn(true)
                            } else {
                                window.addFlags(WindowManager.LayoutParams.FLAG_SHOW_WHEN_LOCKED or WindowManager.LayoutParams.FLAG_TURN_SCREEN_ON)
                            }
                        }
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
                                            check(EGL14.eglChooseConfig(d, intArrayOf(EGL14.EGL_RENDERABLE_TYPE, 0x40, EGL14.EGL_SURFACE_TYPE, EGL14.EGL_WINDOW_BIT, EGL14.EGL_RED_SIZE, 8, EGL14.EGL_GREEN_SIZE, 8, EGL14.EGL_BLUE_SIZE, 8, EGL14.EGL_ALPHA_SIZE, 8, EGL14.EGL_NONE), 0, configs, 0, 1, count, 0))
                                            c = EGL14.eglCreateContext(d, configs[0], EGL14.EGL_NO_CONTEXT, intArrayOf(EGL14.EGL_CONTEXT_CLIENT_VERSION, 3, EGL14.EGL_NONE), 0)
                                            s = EGL14.eglCreateWindowSurface(d, configs[0], holder.surface, intArrayOf(EGL14.EGL_NONE), 0)
                                            check(EGL14.eglMakeCurrent(d, s, s, c))
                                            val w = IntArray(1)
                                            val h = IntArray(1)
                                            EGL14.eglQuerySurface(d, s, EGL14.EGL_WIDTH, w, 0)
                                            EGL14.eglQuerySurface(d, s, EGL14.EGL_HEIGHT, h, 0)
                                            dimensions.set("${w[0]}x${h[0]}")
                                            fun shader(type: Int, source: String): Int {
                                                val id = GLES30.glCreateShader(type)
                                                GLES30.glShaderSource(id, source)
                                                GLES30.glCompileShader(id)
                                                return id
                                            }
                                            val program = GLES30.glCreateProgram()
                                            GLES30.glAttachShader(program, shader(GLES30.GL_VERTEX_SHADER, "#version 300 es\nprecision highp float;out vec2 uv;void main(){vec2 p=vec2((gl_VertexID<<1)&2,gl_VertexID&2);uv=p;gl_Position=vec4(p*2.-1.,0,1);}"))
                                            GLES30.glAttachShader(program, shader(GLES30.GL_FRAGMENT_SHADER, "#version 300 es\nprecision highp float;in vec2 uv;uniform float camera;out vec4 color;void main(){vec2 p=uv*vec2(40.,24.)+vec2(camera,0.);color=vec4(.5+.4*sin(p.x+p.y),.5+.4*cos(p.y*1.7),.5+.4*sin(p.x*.7-p.y),1.);if(uv.x>.4&&uv.x<.5&&uv.y>.3&&uv.y<.7)color=vec4(.1,.2,.9,1.);}"))
                                            GLES30.glLinkProgram(program)
                                            val status = IntArray(1)
                                            GLES30.glGetProgramiv(program, GLES30.GL_LINK_STATUS, status, 0)
                                            check(status[0] != 0) { GLES30.glGetProgramInfoLog(program) }
                                            GLES30.glUseProgram(program)
                                            val camera = GLES30.glGetUniformLocation(program, "camera")
                                            val vao = IntArray(1)
                                            GLES30.glGenVertexArrays(1, vao, 0)
                                            GLES30.glBindVertexArray(vao[0])
                                            while (!stop.get()) {
                                                GLES30.glViewport(0, 0, w[0], h[0])
                                                GLES30.glUniform1f(camera, frames.get() * 0.09f)
                                                GLES30.glDrawArrays(GLES30.GL_TRIANGLES, 0, 3)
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
            awaitFrames(90)
            fun measureRate(): Double {
                val before = frames.get()
                val start = SystemClock.elapsedRealtimeNanos()
                SystemClock.sleep(3000)
                error.get()?.let { throw AssertionError("renderer failed", it) }
                return (frames.get() - before) * 1e9 / (SystemClock.elapsedRealtimeNanos() - start)
            }
            val baseline = measureRate()
            shell("setprop debug.rgt.fg.shared_capture 1")
            level(2)
            awaitFrames(frames.get() + 60)
            val shared = measureRate()
            level(0)
            awaitFrames(frames.get() + 60)
            shell("setprop debug.rgt.fg.shared_capture 0")
            level(2)
            awaitFrames(frames.get() + 60)
            val generated = measureRate()
            level(0)
            awaitFrames(frames.get() + 60)
            val recovered = measureRate()
            android.util.Log.i("FrameGenThroughput", "size=${dimensions.get()} baselineFPS=$baseline sharedFPS=$shared isolatedFPS=$generated afterDisableFPS=$recovered")
            assertTrue("retiring generation stalled the source: $recovered", recovered >= baseline * 0.85)
            assertTrue("native baseline was not 60 FPS: $baseline", baseline > 50)
            assertTrue("frame generation stalled the source: baseline=$baseline enabled=$generated", generated >= baseline * 0.85)
        } finally {
            shell("setprop debug.rgt.fg.shared_capture ${oldMode.ifEmpty { "0" }}")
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
