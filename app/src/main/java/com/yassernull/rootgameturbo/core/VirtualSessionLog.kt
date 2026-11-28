package com.yassernull.rootgameturbo.core

import android.content.Context
import java.io.File
import java.util.concurrent.atomic.AtomicBoolean

object VirtualSessionLog {
    private val running = AtomicBoolean(false)

    @Volatile private var reader: Thread? = null

    @Volatile private var process: Process? = null
    private lateinit var file: File

    @Synchronized fun start(context: Context, packageName: String) {
        stop()
        file = File(context.filesDir, "virtual-session.log")
        file.writeText("Session: $packageName\n")
        running.set(true)
        val target = packageName
        reader = Thread({
            try {
                val child = ProcessBuilder("logcat", "-v", "threadtime", "-T", "1").redirectErrorStream(true).start()
                process = child
                child.inputStream.bufferedReader().useLines { lines ->
                    lines.forEach { line ->
                        if (!running.get()) return@forEach
                        if (line.contains(target) || line.contains("Arm32Bridge") || line.contains("zbridge") || line.contains("AndroidRuntime") || line.contains("DEBUG")) {
                            synchronized(this) {
                                if (file.length() < 4L * 1024 * 1024) file.appendText(line + "\n")
                            }
                        }
                    }
                }
            } catch (error: Exception) {
                synchronized(this) { file.appendText("Log capture failed: ${error.message}\n") }
            }
        }, "virtual-session-log").apply {
            isDaemon = true
            start()
        }
    }

    @Synchronized fun stop() {
        running.set(false)
        process?.destroy()
        process = null
        reader = null
    }

    @Synchronized fun read(context: Context): String = File(context.filesDir, "virtual-session.log").let { if (it.isFile) it.readText() else "" }
}
