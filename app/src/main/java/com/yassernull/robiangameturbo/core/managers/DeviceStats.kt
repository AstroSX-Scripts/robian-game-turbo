// Temperatures, memory and ping of this phone
package com.yassernull.robiangameturbo.core.managers

import android.app.ActivityManager
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.opengl.EGL14
import android.opengl.EGLConfig
import android.opengl.GLES20
import android.os.BatteryManager
import android.os.SystemClock
import java.io.File
import java.net.InetSocketAddress
import java.net.Socket
import kotlin.math.ceil

/** Null where the phone does not tell. */
data class DeviceStats(
    val cpuTemperature: Int? = null,
    val deviceTemperature: Int? = null,
    val usedMemory: Long = 0,
    val totalMemory: Long = 0,
    val ping: Int? = null,
) {
    /** Used memory in GiB, and the total in whole GiB; null while unknown. */
    val memoryGib: Pair<Double, Int>? get() = memoryGib(usedMemory, totalMemory)

    companion object {
        private const val GIB = 1024.0 * 1024.0 * 1024.0

        // The system keeps a part of the memory for itself, so the total is rounded up.
        fun memoryGib(used: Long, total: Long): Pair<Double, Int>? = if (total <= 0) null else used / GIB to ceil(total / GIB).toInt()
    }
}

/** Reads [DeviceStats]. Not for the main thread: the ping waits for the network. */
class DeviceStatsReader(private val context: Context, askRoot: Boolean = true) {
    private val cpuZones: List<File> by lazy {
        File("/sys/class/thermal").listFiles { zone -> zone.name.startsWith("thermal_zone") }.orEmpty().filter { zone ->
            val type = runCatching { File(zone, "type").readText().trim().lowercase() }.getOrDefault("")
            isCpu(type) && temperature(zone) != null
        }
    }
    private var pingedAt = 0L
    private var ping: Int? = null

    fun read(withPing: Boolean): DeviceStats {
        val memory = ActivityManager.MemoryInfo()
        (context.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager).getMemoryInfo(memory)
        if (withPing) {
            val now = SystemClock.elapsedRealtime()
            if (pingedAt == 0L || now - pingedAt >= PING_INTERVAL_MS) {
                pingedAt = now
                ping = measurePing()
            }
        }
        val battery = context.registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
        return DeviceStats(
            cpuTemperature = cpuZones.mapNotNull(::temperature).maxOrNull() ?: temperatureWithRoot(),
            deviceTemperature = battery?.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, 0)?.takeIf { it > 0 }?.let { (it + 5) / 10 },
            usedMemory = memory.totalMem - memory.availMem,
            totalMemory = memory.totalMem,
            ping = if (withPing) ping else null,
        )
    }

    private fun isCpu(type: String) = type.startsWith("cpu-") || type.startsWith("cpu_") || type in CPU_ZONES

    // Many phones hide the sensors from apps. Root is asked for once here, and read less often.
    private val rootAllowed by lazy { askRoot && CpuTuning.hasRoot() }
    private var rootReadAt = 0L
    private var rootTemperature: Int? = null

    private fun temperatureWithRoot(): Int? {
        val now = SystemClock.elapsedRealtime()
        if (rootReadAt != 0L && now - rootReadAt < ROOT_INTERVAL_MS) return rootTemperature
        rootReadAt = now
        if (!rootAllowed) return null
        rootTemperature = CpuTuning.run("for z in /sys/class/thermal/thermal_zone*; do echo \$(cat \$z/type) \$(cat \$z/temp 2>/dev/null); done")
            ?.lines()?.map { it.trim().lowercase().split(' ') }
            ?.filter { it.size == 2 && isCpu(it[0]) }?.mapNotNull { degrees(it[1]) }?.maxOrNull()
        return rootTemperature
    }

    private fun temperature(zone: File): Int? = runCatching { File(zone, "temp").readText() }.getOrNull()?.let(::degrees)

    private fun degrees(text: String): Int? {
        val raw = text.trim().toIntOrNull() ?: return null
        return (if (raw >= 1000) raw / 1000 else raw).takeIf { it in 1..150 }
    }

    // The time to open a connection: the phone's own connection, not the game's server.
    private fun measurePing(): Int? = runCatching {
        Socket().use { socket ->
            val start = SystemClock.elapsedRealtimeNanos()
            socket.connect(InetSocketAddress(PING_HOST, PING_PORT), PING_TIMEOUT_MS)
            ((SystemClock.elapsedRealtimeNanos() - start) / 1_000_000).toInt().coerceAtLeast(1)
        }
    }.getOrNull()

    private companion object {
        val CPU_ZONES = setOf("cpu", "mtktscpu", "soc_max", "tsens_tz_sensor0", "exynos-big", "big", "cluster0")
        const val PING_HOST = "1.1.1.1"
        const val PING_PORT = 443
        const val PING_TIMEOUT_MS = 1500
        const val ROOT_INTERVAL_MS = 3000L
        const val PING_INTERVAL_MS = 2000L
    }
}

/** The GPU's name as its driver gives it. Uses a context of its own; call it off the main thread. */
fun readGpuName(): String? = runCatching {
    val display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY)
    EGL14.eglInitialize(display, null, 0, null, 0)
    val configs = arrayOfNulls<EGLConfig>(1)
    EGL14.eglChooseConfig(display, intArrayOf(EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT, EGL14.EGL_SURFACE_TYPE, EGL14.EGL_PBUFFER_BIT, EGL14.EGL_NONE), 0, configs, 0, 1, IntArray(1), 0)
    val context = EGL14.eglCreateContext(display, configs[0], EGL14.EGL_NO_CONTEXT, intArrayOf(EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE), 0)
    val surface = EGL14.eglCreatePbufferSurface(display, configs[0], intArrayOf(EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE), 0)
    try {
        EGL14.eglMakeCurrent(display, surface, surface, context)
        GLES20.glGetString(GLES20.GL_RENDERER)?.replace("(TM)", "")?.replace(Regex("\\s+"), " ")?.trim()
    } finally {
        // The display is shared with the app's own drawing, so it is not terminated.
        EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT)
        EGL14.eglDestroySurface(display, surface)
        EGL14.eglDestroyContext(display, context)
    }
}.getOrNull()?.takeIf { it.isNotBlank() }
