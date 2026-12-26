// CPU governor and frequencies while a game runs; needs root
package com.yassernull.robiangameturbo.core.managers

import android.content.Context
import android.util.Log

/**
 * Applies a game's CPU settings with root and puts the phone's own back when the
 * game closes. They are kept on disk, so they also come back after this app was
 * killed. Every function blocks while root answers.
 *
 * - PERFORMANCE_MODE: true runs every core with the performance governor.
 * - CPU_GOVERNOR, CPU_MIN_FREQUENCY, CPU_MAX_FREQUENCY: "Default" or a value.
 */
object CpuTuning {
    const val PERFORMANCE_KEY = "PERFORMANCE_MODE"
    const val GOVERNOR_KEY = "CPU_GOVERNOR"
    const val MIN_KEY = "CPU_MIN_FREQUENCY"
    const val MAX_KEY = "CPU_MAX_FREQUENCY"
    val KEYS = setOf(PERFORMANCE_KEY, GOVERNOR_KEY, MIN_KEY, MAX_KEY)

    private const val TAG = "CpuTuning"
    private const val SAVED = "cpu_tuning"
    private const val POLICIES = "/sys/devices/system/cpu/cpufreq/policy"
    private val SAFE = Regex("[A-Za-z0-9_-]+")
    private val SAVED_LINE = Regex("(\\d+) ([A-Za-z0-9_-]+) (\\d+) (\\d+)")

    @Volatile private var root = false

    /** Whether the user gives this app root. A refusal is not kept: root may be given later. */
    fun hasRoot(): Boolean = root || (suAvailable() && run("id") != null).also { root = it }

    private fun suAvailable(): Boolean = try {
        ProcessBuilder("which", "su").start().waitFor() == 0
    } catch (_: Exception) {
        false
    }

    /** The commands for [values], or none when they ask for nothing. */
    fun commands(values: Map<String, String>): List<String> {
        val performance = values[PERFORMANCE_KEY].toBoolean()
        val governor = if (performance) "performance" else values[GOVERNOR_KEY]?.takeIf { it != "Default" && SAFE.matches(it) }
        val lowest = kilohertz(values[MIN_KEY])
        val highest = kilohertz(values[MAX_KEY])
        return buildList {
            governor?.let { add("for p in $POLICIES*; do echo $it > \$p/scaling_governor; done") }
            // The highest first: a lowest above the present highest is refused.
            highest?.let { add("for p in $POLICIES*; do echo $it > \$p/scaling_max_freq; done") }
            lowest?.let { add("for p in $POLICIES*; do echo $it > \$p/scaling_min_freq; done") }
        }
    }

    private fun kilohertz(value: String?): Long? = value?.removeSuffix("GHz")?.trim()?.toDoubleOrNull()?.takeIf { it > 0 }?.let { Math.round(it * 1_000_000) }

    @Synchronized
    fun apply(context: Context, values: Map<String, String>) {
        val commands = commands(values)
        if (commands.isEmpty()) return restore(context)
        if (!hasRoot()) return
        val prefs = context.getSharedPreferences(SAVED, Context.MODE_PRIVATE)
        if (prefs.getString(SAVED, null) == null) {
            val now = run("for p in $POLICIES*; do echo \${p##*policy} \$(cat \$p/scaling_governor \$p/scaling_min_freq \$p/scaling_max_freq); done")
            if (now == null || now.lines().none { SAVED_LINE.matches(it.trim()) }) {
                Log.w(TAG, "The phone's CPU settings cannot be read, so they are not changed")
                return
            }
            prefs.edit().putString(SAVED, now).commit()
        }
        // From the phone's own settings each time, so one that was turned off is undone.
        run((restoring(prefs.getString(SAVED, null).orEmpty()) + commands).joinToString("; "))
    }

    @Synchronized
    fun restore(context: Context) {
        val prefs = context.getSharedPreferences(SAVED, Context.MODE_PRIVATE)
        val saved = prefs.getString(SAVED, null) ?: return
        if (run(restoring(saved).joinToString("; ")) != null) prefs.edit().remove(SAVED).commit()
    }

    /** The commands that put back what [saved] lists: policy, governor, lowest and highest frequency. */
    fun restoring(saved: String): List<String> = saved.lines().mapNotNull { SAVED_LINE.matchEntire(it.trim()) }.map { line ->
        val (policy, governor, lowest, highest) = line.destructured
        val path = "$POLICIES$policy"
        "echo $highest > $path/scaling_max_freq; echo $lowest > $path/scaling_min_freq; echo $governor > $path/scaling_governor"
    }

    internal fun run(command: String): String? = try {
        val process = ProcessBuilder("su", "-c", command).redirectErrorStream(true).start()
        val output = process.inputStream.bufferedReader().readText()
        if (process.waitFor() == 0) output else null.also { Log.w(TAG, "Root command failed: ${output.take(200)}") }
    } catch (_: Exception) {
        null
    }
}
