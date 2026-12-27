// CPU governor and frequencies while a game runs; needs root
package com.yassernull.robiangameturbo.core.managers

import android.content.Context
import android.os.Process
import android.util.Log
import java.io.File

/**
 * Applies a game's CPU settings with root and puts the phone's own back when the
 * game closes. If this app is killed first, a root process that watches it does so;
 * they are also kept on disk for the app's next start. Every function blocks while
 * root answers.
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

    // The process id of the root process that watches this app.
    private var watcher: Int? = null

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
        val saved = prefs.getString(SAVED, null).orEmpty()
        if (watcher == null) {
            val file = File(context.applicationInfo.dataDir, "shared_prefs/$SAVED.xml").path
            watcher = run(watching(Process.myPid(), context.packageName, saved, file))?.trim()?.toIntOrNull()
        }
        // From the phone's own settings each time, so one that was turned off is undone.
        run((restoring(saved) + commands).joinToString("; "))
    }

    @Synchronized
    fun restore(context: Context) {
        val prefs = context.getSharedPreferences(SAVED, Context.MODE_PRIVATE)
        val saved = prefs.getString(SAVED, null) ?: return
        if (run(restoring(saved).joinToString("; ")) == null) return
        prefs.edit().remove(SAVED).commit()
        watcher?.let { run("kill $it 2>/dev/null; true") }
        watcher = null
    }

    /**
     * Starts a process that waits for [pid], this app, to end, then puts back what [saved] lists and
     * deletes [file], which holds it. Prints its process id. It leaves the app's process group and
     * cgroup, with which Android would kill it too.
     */
    internal fun watching(pid: Int, name: String, saved: String, file: String): String {
        val wait = "while grep -q $name /proc/$pid/cmdline; do sleep 2; done"
        val script = "echo \$\$ > /sys/fs/cgroup/cgroup.procs; $wait; ${restoring(saved).joinToString("; ")}; rm -f $file"
        return "setsid sh -c '$script' </dev/null >/dev/null 2>&1 & echo \$!"
    }

    /** The commands that put back what [saved] lists: policy, governor, lowest and highest frequency. */
    fun restoring(saved: String): List<String> = saved.lines().mapNotNull { SAVED_LINE.matchEntire(it.trim()) }.map { line ->
        val (policy, governor, lowest, highest) = line.destructured
        val path = "$POLICIES$policy"
        "echo $highest > $path/scaling_max_freq; echo $lowest > $path/scaling_min_freq; echo $governor > $path/scaling_governor"
    }

    internal fun run(command: String): String? {
        val result = RootShell.run(command) ?: return null
        if (result.isSuccess) return result.out.joinToString("\n")
        Log.w(TAG, "Root command failed: ${(result.err + result.out).joinToString(" ").take(200)}")
        return null
    }
}
