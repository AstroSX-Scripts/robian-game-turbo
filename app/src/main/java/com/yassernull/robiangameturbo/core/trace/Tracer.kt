// Runs the root tracer against guest processes and collects breakpoints.txt
package com.yassernull.robiangameturbo.core.trace

import android.content.Context
import android.util.Log
import top.niunaijun.blackbox.core.HookSwitch
import java.io.File
import java.io.OutputStream

object Tracer {
    const val OUTPUT_FILE = "breakpoints.txt"
    private const val TAG = "Tracer"
    private const val PREFS = "tracer"
    private const val RULES_FILE = "trace_rules"
    private const val EXECUTABLE = "libtracer.so"
    private const val MAX_OUTPUT_BYTES = 16L * 1024 * 1024
    private val suPaths = listOf("/system/bin/su", "/system/xbin/su", "/debug_ramdisk/su", "/sbin/su", "/data/adb/ksu/bin/su")
    private val slotPattern = Regex("hw slots: breakpoints=(\\d+) watchpoints=(\\d+)")

    private class Session(val process: Process, val input: OutputStream)

    private val sessions = mutableMapOf<Int, Session>()
    private val attempted = mutableSetOf<Int>()

    /** Whether this device has the tracer: it is built for arm64-v8a alone, whose debug registers it uses. */
    fun isAvailable(context: Context): Boolean = executable(context).isFile

    private fun executable(context: Context) = File(context.applicationInfo.nativeLibraryDir, EXECUTABLE)

    /** The rules of [game], kept beside its switches. */
    fun rules(filesDir: File, game: String): String = rulesFile(filesDir, game).takeIf(File::isFile)?.readText().orEmpty()

    fun setRules(filesDir: File, game: String, rules: String) {
        val file = rulesFile(filesDir, game)
        file.parentFile?.mkdirs()
        file.writeText(rules)
    }

    private fun rulesFile(filesDir: File, game: String) = File(HookSwitch.folder(filesDir, game), RULES_FILE)

    fun slots(context: Context): Pair<Int, Int>? {
        val prefs = prefs(context)
        val breakpoints = prefs.getInt("hw_breakpoints", -1)
        return if (breakpoints < 0) null else breakpoints to prefs.getInt("hw_watchpoints", 0)
    }

    @Synchronized fun startSession(context: Context) {
        stop()
        attempted.clear()
        File(context.filesDir, OUTPUT_FILE).delete()
    }

    @Synchronized fun attach(context: Context, game: String, pid: Int) {
        if (!HookSwitch.isOn(context.filesDir, game, HookSwitch.Part.TRACER) || !attempted.add(pid)) return
        val app = context.applicationContext
        val output = File(app.filesDir, OUTPUT_FILE)
        val parsed = TraceRules.parse(rules(app.filesDir, game))
        if (parsed.rules.isEmpty() || parsed.errors.isNotEmpty()) {
            append(output, "# PID $pid: not traced, the rules have ${parsed.errors.size} errors and ${parsed.rules.size} valid rules\n")
            return
        }
        val executable = executable(app)
        if (!executable.isFile) {
            append(output, "# PID $pid: $EXECUTABLE is missing from this build\n")
            return
        }
        val su = suPaths.firstOrNull { File(it).exists() }
        val command = if (su != null) listOf(su, "-c", "${executable.absolutePath} $pid") else listOf(executable.absolutePath, pid.toString())
        val process = runCatching {
            ProcessBuilder(command).redirectErrorStream(true).start()
        }.getOrElse {
            append(output, "# PID $pid: could not start the tracer (${it.message})\n")
            return
        }
        val session = Session(process, process.outputStream)
        sessions[pid] = session
        runCatching {
            session.input.write(TraceRules.encode(parsed.rules).toByteArray())
            session.input.flush()
        }
        append(output, "# Tracer: PID $pid, ${parsed.rules.size} rules, ${if (su != null) "root via $su" else "no root (same app user)"}\n")
        Log.i(TAG, "Tracing PID $pid with ${parsed.rules.size} rules")
        Thread({
            runCatching {
                process.inputStream.bufferedReader().useLines { lines ->
                    lines.forEach { line ->
                        append(output, "[$pid] $line\n")
                        if (line.contains("] # ")) {
                            Log.i(TAG, "PID $pid: ${line.substringAfter("] # ")}")
                            slotPattern.find(line)?.let { match ->
                                prefs(app).edit()
                                    .putInt("hw_breakpoints", match.groupValues[1].toInt())
                                    .putInt("hw_watchpoints", match.groupValues[2].toInt())
                                    .apply()
                            }
                        }
                    }
                }
            }
            val code = runCatching { process.waitFor() }.getOrDefault(-1)
            append(output, "# PID $pid: tracer exited with code $code\n")
            synchronized(this) { if (sessions[pid] === session) sessions.remove(pid) }
        }, "tracer-$pid").apply {
            isDaemon = true
            start()
        }
    }

    @Synchronized fun stop() {
        sessions.values.forEach { session ->
            runCatching { session.input.close() }
            Thread {
                runCatching {
                    if (!session.process.waitFor(3, java.util.concurrent.TimeUnit.SECONDS)) session.process.destroy()
                }
            }.start()
        }
        sessions.clear()
    }

    @Synchronized private fun append(file: File, text: String) {
        if (file.length() > MAX_OUTPUT_BYTES) return
        file.appendText(text)
    }

    private fun prefs(context: Context) = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
}
