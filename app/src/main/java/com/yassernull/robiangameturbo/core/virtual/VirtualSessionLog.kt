package com.yassernull.robiangameturbo.core.virtual

import android.app.ActivityManager
import android.app.ApplicationExitInfo
import android.content.Context
import android.os.Build
import android.os.SystemClock
import android.util.AtomicFile
import android.util.Log
import com.yassernull.robiangameturbo.core.managers.ShizukuLogcat
import com.yassernull.robiangameturbo.core.trace.Tracer
import top.niunaijun.blackbox.core.HookSwitch
import java.io.File
import java.util.zip.ZipEntry
import java.util.zip.ZipFile
import java.util.zip.ZipOutputStream

/** Diagnostics for the last virtual launch. The host reads process exits after a guest dies. */
object VirtualSessionLog {
    private const val PREFS = "virtual_session_diagnostics"
    private const val MARKER = "virtual-diagnostic-session"
    private const val TAG = "VirtualSessionLog"
    private const val MAX_LOG_BYTES = 2L * 1024 * 1024

    // Every process's log is larger: keep more of it.
    private const val MAX_FULL_LOG_BYTES = 8L * 1024 * 1024

    // Finished sessions, each kept as the zip that Share sends, named
    // "<started at>_<package>.zip"; the newest ones are kept.
    private const val ARCHIVE_DIR = "session-logs"
    private const val KEPT_ARCHIVES = 10

    /** A saved session: the game, when it started, and its zip, or null for the latest session, zipped when shared. */
    data class SavedSession(val packageName: String, val startedAt: Long, val archive: File?)

    @Volatile private var logLimit = MAX_LOG_BYTES

    @Volatile private var generation = 0L

    @Volatile private var process: Process? = null

    @Volatile private var shizukuCapture: java.io.Closeable? = null

    /** Turns the recording of [game]'s launches on or off; off also ends the one in progress. */
    @Synchronized fun setLogsEnabled(context: Context, game: String, enabled: Boolean) {
        val app = context.applicationContext
        HookSwitch.set(app.filesDir, game, HookSwitch.Part.SESSION_LOG, enabled)
        if (!enabled && app.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString("package", null) == game) {
            stop()
            File(app.filesDir, MARKER).delete()
        }
    }

    @Synchronized fun start(context: Context, packageName: String) {
        stop()
        val app = context.applicationContext
        archiveLatest(app)
        if (!HookSwitch.isOn(app.filesDir, packageName, HookSwitch.Part.SESSION_LOG)) {
            File(app.filesDir, MARKER).delete()
            return
        }
        val startedAt = System.currentTimeMillis()
        app.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit()
            .putString("package", packageName)
            .putLong("started_at", startedAt)
            .putLong("last_exit_at", 0L)
            .putLong("crash_at", 0L)
            .putLong("shown_at", 0L)
            .commit()
        // Atomic file, not SharedPreferences: guest processes read this before IO hooks.
        val marker = AtomicFile(File(app.filesDir, MARKER))
        val stream = marker.startWrite()
        try {
            stream.write("$startedAt\n$packageName\n".toByteArray(Charsets.UTF_8))
            marker.finishWrite(stream)
        } catch (error: Exception) {
            marker.failWrite(stream)
            throw error
        }
        val directories = File(app.filesDir, "virtual-diagnostics")
        File(directories, startedAt.toString()).mkdirs()
        // Keep the current and two previous sessions. Old running guests use their own paths.
        directories.listFiles()?.filter { it.isDirectory && it.name.toLongOrNull() != null }
            ?.sortedByDescending { it.name.toLong() }?.drop(3)?.forEach { it.deleteRecursively() }
        app.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit()
            .remove("processed_exits").commit()
        File(app.filesDir, "virtual-java-crash.log").delete()
        File(app.filesDir, "virtual-tombstone.pb").delete()
        File(app.filesDir, "virtual-crash-report.log").delete()
        app.filesDir.listFiles { file ->
            file.name.startsWith("virtual-native-crash-") && file.name.endsWith(".log")
        }?.forEach(File::delete)
        Tracer.startSession(app)
        val sessionFile = File(app.filesDir, "virtual-session.log")
        sessionFile.writeText("Session: $packageName\nStarted: $startedAt\n")
        val token = ++generation
        Thread({
            try {
                val buffers = listOf("-b", "main", "-b", "system", "-b", "crash", "-v", "threadtime")
                // With Shizuku, logcat runs as the shell user and sees every process:
                // the system server, SurfaceFlinger and crash dumps, not only this app.
                // It starts from the session start, so lines logged while it connects are kept.
                val since = String.format(java.util.Locale.ROOT, "%d.%03d", startedAt / 1000, startedAt % 1000)
                val capture = ShizukuLogcat.open(app, buffers + listOf("-T", since))
                val input = if (capture != null) {
                    synchronized(this) {
                        if (generation == token) shizukuCapture = capture else capture.close()
                    }
                    logLimit = MAX_FULL_LOG_BYTES
                    appendTail(sessionFile, "Log source: Shizuku (all processes)\n")
                    capture.input
                } else {
                    // Without Shizuku the app reads its own log, which needs no permission: every
                    // line of its own processes, the virtual games' included, as they run as this app.
                    // It starts from the session start too.
                    val child = ProcessBuilder(listOf("logcat") + buffers + listOf("-T", since))
                        .redirectErrorStream(true).start()
                    synchronized(this) {
                        if (generation == token) process = child else child.destroy()
                    }
                    logLimit = MAX_LOG_BYTES
                    val reason = ShizukuLogcat.lastFailure.ifBlank { "grant Shizuku for every process's log" }
                    appendTail(sessionFile, "Log source: app only ($reason)\n")
                    child.inputStream
                }
                input.bufferedReader().use { reader ->
                    // Lines are written in batches: a whole-device log can be hundreds of lines a second.
                    val pending = StringBuilder()
                    while (generation == token) {
                        // Capture every line visible. A tag filter can hide the only crash clue.
                        val line = reader.readLine() ?: break
                        pending.append(line).append('\n')
                        if (pending.length >= 64 * 1024 || !reader.ready()) {
                            appendTail(sessionFile, pending.toString())
                            pending.setLength(0)
                        }
                    }
                    if (pending.isNotEmpty()) appendTail(sessionFile, pending.toString())
                }
            } catch (error: Exception) {
                if (generation == token) appendTail(sessionFile, "Log capture failed: ${error.message}\n")
            }
        }, "virtual-session-log").apply {
            isDaemon = true
            start()
        }
        Thread({
            val manager = app.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager
            val deadline = SystemClock.elapsedRealtime() + 30_000L
            var seen = false
            var absentChecks = 0
            while (generation == token) {
                Thread.sleep(500)
                // Poll exits even while a different guest/service stays alive.
                refresh(app)
                val targetPids = sessionIdentities(app, startedAt).filterValues { it.guest == packageName }.keys
                targetPids.forEach { Tracer.attach(app, packageName, it) }
                val exists = manager.runningAppProcesses.orEmpty().any { it.pid in targetPids }
                if (exists) {
                    seen = true
                    absentChecks = 0
                } else if (seen) {
                    absentChecks++
                    if (absentChecks >= 3) break
                } else if (SystemClock.elapsedRealtime() >= deadline) {
                    break
                }
            }
            // Exit records may arrive late. UI refresh also queries them.
            Thread.sleep(2000)
            synchronized(this) {
                if (generation == token) {
                    refresh(app)
                    stop()
                }
            }
        }, "virtual-session-watch").apply {
            isDaemon = true
            start()
        }
    }

    @Synchronized fun stop() {
        generation++
        process?.destroy()
        process = null
        shizukuCapture?.let { capture -> runCatching { capture.close() } }
        shizukuCapture = null
    }

    /** Called from the guest's uncaught-exception hook before Android terminates it. */
    fun recordJavaCrash(context: Context, thread: Thread, error: Throwable) {
        runCatching {
            File(context.filesDir, "virtual-java-crash.log").writeText(
                "Time: ${System.currentTimeMillis()}\nPID: ${android.os.Process.myPid()}\n" +
                    "Thread: ${thread.name}\n${error.stackTraceToString()}\n",
            )
        }.onFailure { Log.e(TAG, "Could not save guest Java crash", it) }
    }

    /** Query Android's durable exit records; run off the UI thread. */
    @Synchronized fun refresh(context: Context) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return
        val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        val startedAt = prefs.getLong("started_at", 0L)
        val guestPackage = prefs.getString("package", null) ?: return
        if (startedAt == 0L) return
        val activityManager = context.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager
        val exits = runCatching {
            activityManager.getHistoricalProcessExitReasons(context.packageName, 0, 32)
        }.getOrElse {
            appendTail(File(context.filesDir, "virtual-session.log"), "Exit lookup failed: ${it.message}\n")
            return
        }
        val processed = prefs.getStringSet("processed_exits", emptySet()).orEmpty().toMutableSet()
        val identities = sessionIdentities(context, startedAt)
        fun exitKey(exit: ApplicationExitInfo) = "${exit.pid}:${exit.timestamp}:${exit.reason}"
        val guestExits = exits.filter {
            val identity = identities[it.pid]
            it.timestamp >= startedAt &&
                exitKey(it) !in processed &&
                identity != null &&
                identity.boundAt <= it.timestamp
        }.sortedBy { it.timestamp }
        for (exit in guestExits) {
            val identity = identities.getValue(exit.pid)
            val target = identity.guest == guestPackage
            val report = buildString {
                append("Virtual app: ${identity.guest}\n")
                append("Guest process: ${identity.process}\n")
                append("Role: ${if (target) "target game" else "other guest/service"}\n")
                append("Process: ${exit.processName} (PID ${exit.pid})\n")
                append("Exit time: ${exit.timestamp}\n")
                append("Reason: ${reasonName(exit.reason)} (${exit.reason})\n")
                append("Status/signal: ${exit.status}\n")
                if (exit.reason == ApplicationExitInfo.REASON_CRASH_NATIVE || exit.reason == ApplicationExitInfo.REASON_SIGNALED) {
                    signalName(exit.status)?.let { append("Signal name: $it\n") }
                }
                append("Memory: PSS ${exit.pss} KB, RSS ${exit.rss} KB\n")
                exit.description?.takeIf(String::isNotBlank)?.let { append("System detail: $it\n") }
                if (exit.reason == ApplicationExitInfo.REASON_CRASH_NATIVE && Build.VERSION.SDK_INT >= 31) {
                    val saved = runCatching {
                        exit.traceInputStream?.use { input ->
                            File(sessionDirectory(context, startedAt), "${exit.pid}.tombstone.pb").outputStream().use { output -> input.copyTo(output) }
                        }
                    }.getOrNull()
                    if (saved != null) append("Native tombstone saved (protobuf): ${exit.pid}.tombstone.pb\n")
                }
                val crashFile = File(sessionDirectory(context, startedAt), "${exit.pid}.java")
                if (crashFile.isFile && crashFile.length() in 1L..(256L * 1024)) {
                    val stack = crashFile.readText()
                    if (stack.contains("PID: ${exit.pid}\n")) {
                        val cause = stack.lineSequence().filter { it.trimStart().startsWith("Caused by:") }.lastOrNull()
                            ?: stack.lineSequence().dropWhile { !it.startsWith("Time: ") }.drop(1).firstOrNull()
                        cause?.let { append("Recorded Java exception: ${it.trim()}\n") }
                        append("\nJava stack trace:\n")
                        append(stack.take(64 * 1024))
                    }
                }
                val journal = File(sessionDirectory(context, startedAt), "${exit.pid}.events")
                if (journal.isFile && journal.length() in 1L..(256L * 1024)) {
                    val events = journal.readLines().takeLast(40).joinToString("\n").takeLast(24 * 1024)
                    if (events.isNotBlank()) append("\n--- Pre-crash events (context, not proof of cause) ---\n$events\n")
                }
                // crash_dump runs in a different PID; match the explicit target thread,
                // rather than filtering by the log emitter PID. Only the process leader
                // can be attributed with certainty using this pattern.
                val attachMarker = "failed to attach to thread ${exit.pid}, already traced by "
                val attachEvidence = runCatching {
                    File(context.filesDir, "virtual-session.log").useLines { lines ->
                        lines.filter { it.contains("crash_dump") && it.contains(attachMarker) }
                            .take(8).toList()
                    }
                }.getOrDefault(emptyList())
                if (attachEvidence.isNotEmpty()) {
                    append("\n--- Android crash-dump failure (not root cause) ---\n")
                    append(attachEvidence.joinToString("\n"))
                    append('\n')
                }
                val nativeEvidence = if (exit.reason == ApplicationExitInfo.REASON_CRASH_NATIVE ||
                    exit.reason == ApplicationExitInfo.REASON_SIGNALED
                ) {
                    nativeEventSummary(context, startedAt, exit.pid)
                } else {
                    null
                }
                if (nativeEvidence != null) {
                    append("\n--- Native process evidence ---\n")
                    append(nativeEvidence)
                    append('\n')
                } else if (exit.reason == ApplicationExitInfo.REASON_SIGNALED) {
                    append("Native fault context: unavailable for this PID.\n")
                }
            }
            appendTail(File(context.filesDir, "virtual-session.log"), "\n--- PROCESS EXIT ---\n$report\n")
            if (isAbnormal(exit)) {
                // Log the short conclusion separately; detailed evidence remains in the export.
                val summary = report.lineSequence().take(10).joinToString("\n").take(3000)
                Log.e("GuestCrash", summary)
                if (target) {
                    File(context.filesDir, "virtual-crash-report.log").writeText(report)
                    prefs.edit().putLong("crash_at", exit.timestamp).apply()
                }
            }
            processed.add(exitKey(exit))
            prefs.edit().putStringSet("processed_exits", processed.toSet()).commit()
        }
    }

    @Synchronized fun pendingCrash(context: Context): String? {
        refresh(context)
        val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        val crashAt = prefs.getLong("crash_at", 0L)
        if (crashAt == 0L || crashAt <= prefs.getLong("shown_at", 0L)) return null
        val report = File(context.filesDir, "virtual-crash-report.log").takeIf(File::isFile)?.readText() ?: return null
        val pid = Regex("PID (\\d+)").find(report)?.groupValues?.getOrNull(1)
        val lines = File(context.filesDir, "virtual-session.log").takeIf(File::isFile)?.readLines().orEmpty()
        val crashMarkers = listOf(
            "JNI DETECTED ERROR",
            "Abort message:",
            "Fatal signal",
            "FATAL EXCEPTION",
            "Native engine wait on a bad address",
            "Exit: signal",
        )
        val anchor = lines.indexOfLast { line ->
            belongsToProcess(line, pid) && crashMarkers.any { line.contains(it, ignoreCase = true) }
        }.takeIf { it >= 0 }
        val excerpt = if (anchor != null) {
            lines.subList((anchor - 5).coerceAtLeast(0), (anchor + 65).coerceAtMost(lines.size))
                .filter { belongsToProcess(it, pid) }
                .joinToString("\n").take(24 * 1024)
        } else {
            lines.asSequence().filter { line ->
                belongsToProcess(line, pid)
            }.toList().takeLast(80).joinToString("\n").takeLast(16 * 1024)
        }
        return if (excerpt.isBlank()) report else "$report\n--- Relevant session log ---\n$excerpt"
    }

    @Synchronized fun markCrashShown(context: Context) {
        val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        prefs.edit().putLong("shown_at", prefs.getLong("crash_at", 0L)).commit()
    }

    /** The log of [game]'s last recorded launch, or nothing. */
    @Synchronized fun read(context: Context, game: String): String {
        refresh(context)
        val session = savedSessions(context).firstOrNull { it.packageName == game } ?: return ""
        val archive = session.archive ?: return File(context.filesDir, "virtual-session.log").readText()
        return ZipFile(archive).use { zip ->
            zip.getEntry("virtual-session.log")?.let { entry -> zip.getInputStream(entry).bufferedReader().use { it.readText() } }.orEmpty()
        }
    }

    fun readPathRedirectLog(context: Context, game: String): String = read(context, game).lineSequence()
        .filter { it.contains("FsProxyClient") || it.contains("FsProxyServer") }.toList().takeLast(500).joinToString("\n")

    /** Every saved session, newest first: the latest one, then the finished ones. */
    @Synchronized fun savedSessions(context: Context): List<SavedSession> {
        val app = context.applicationContext
        val prefs = app.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        val latest = prefs.getString("package", null)
            ?.takeIf { File(app.filesDir, "virtual-session.log").isFile }
            ?.let { SavedSession(it, prefs.getLong("started_at", 0L), null) }
        val archived = archives(app).mapNotNull { file ->
            val (startedAt, packageName) = file.name.removeSuffix(".zip").split('_', limit = 2).takeIf { it.size == 2 } ?: return@mapNotNull null
            startedAt.toLongOrNull()?.let { SavedSession(packageName, it, file) }
        }
        return (listOfNotNull(latest) + archived.filter { it.startedAt != latest?.startedAt }).sortedByDescending { it.startedAt }
    }

    /** The zip Share sends for [session]: its archive, or a new zip of the latest session. */
    @Synchronized fun exportSession(context: Context, session: SavedSession): File = session.archive ?: createExport(context)

    private fun archives(app: Context): List<File> = File(app.filesDir, ARCHIVE_DIR).listFiles { file -> file.isFile && file.extension == "zip" }?.toList().orEmpty()

    // Before a new session clears the files of the last one, keeps them as a zip.
    private fun archiveLatest(app: Context) {
        val prefs = app.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        val packageName = prefs.getString("package", null) ?: return
        val startedAt = prefs.getLong("started_at", 0L)
        if (!File(app.filesDir, "virtual-session.log").isFile) return
        runCatching {
            val directory = File(app.filesDir, ARCHIVE_DIR).apply { mkdirs() }
            createExport(app).copyTo(File(directory, "${startedAt}_$packageName.zip"), overwrite = true)
            archives(app).sortedByDescending { it.name.substringBefore('_').toLongOrNull() ?: 0L }.drop(KEPT_ARCHIVES).forEach(File::delete)
        }.onFailure { Log.w(TAG, "Could not keep the log of the last session", it) }
    }

    @Synchronized fun createExport(context: Context): File {
        refresh(context)
        val directory = File(context.cacheDir, "diagnostics").apply { mkdirs() }
        val outputFile = File(directory, "virtual-session.zip")
        ZipOutputStream(outputFile.outputStream()).use { zip ->
            listOf(
                "virtual-session.log",
                "virtual-crash-report.log",
                "virtual-java-crash.log",
                "virtual-tombstone.pb",
                Tracer.OUTPUT_FILE,
            ).forEach { name ->
                val source = File(context.filesDir, name)
                if (source.isFile) {
                    zip.putNextEntry(ZipEntry(name))
                    source.inputStream().use { it.copyTo(zip) }
                    zip.closeEntry()
                }
            }
            context.filesDir.listFiles { file ->
                file.name.startsWith("virtual-native-crash-") &&
                    file.name.endsWith(".log") &&
                    file.length() in 1L..(2L * 1024 * 1024)
            }?.take(16)?.forEach { source ->
                zip.putNextEntry(ZipEntry(source.name))
                source.inputStream().use { it.copyTo(zip) }
                zip.closeEntry()
            }
            val prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
            val session = sessionDirectory(context, prefs.getLong("started_at", 0L))
            session.listFiles()?.filter { it.isFile && it.length() in 1L..(16L * 1024 * 1024) }
                ?.sortedByDescending(File::lastModified)?.take(64)?.forEach { source ->
                    zip.putNextEntry(ZipEntry("processes/${source.name}"))
                    source.inputStream().use { it.copyTo(zip) }
                    zip.closeEntry()
                }
            val guestPackage = prefs.getString("package", null)
            if (!guestPackage.isNullOrBlank()) {
                val hostData = context.cacheDir.parentFile ?: context.filesDir
                val crashDirectory = File(hostData, "blackbox/data/user/0/$guestPackage/crash")
                val latestDump = crashDirectory.listFiles { file -> file.isFile && file.extension == "dmp" }
                    ?.filter { it.lastModified() >= prefs.getLong("started_at", 0L) }
                    ?.maxByOrNull(File::lastModified)
                if (latestDump != null && latestDump.length() in 1L..(64L * 1024 * 1024)) {
                    zip.putNextEntry(ZipEntry("guest-minidump.dmp"))
                    latestDump.inputStream().use { it.copyTo(zip) }
                    zip.closeEntry()
                }
            }
        }
        return outputFile
    }

    @Synchronized private fun appendTail(file: File, line: String) {
        if (file.length() > logLimit) {
            val bytes = file.readBytes()
            file.writeBytes(bytes.copyOfRange(bytes.size / 2, bytes.size))
        }
        file.appendText(line)
    }
}
