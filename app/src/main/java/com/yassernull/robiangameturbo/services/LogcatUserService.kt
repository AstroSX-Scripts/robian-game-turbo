package com.yassernull.robiangameturbo.services

import android.content.Context
import android.os.ParcelFileDescriptor
import android.util.Log
import java.io.FileOutputStream

/**
 * Runs in Shizuku's process, as the shell user: logcat there reads every
 * process's log (system server, SurfaceFlinger, crash dumps), which the app's
 * own logcat cannot. Output is streamed through a pipe.
 */
class LogcatUserService : ILogcatUserService.Stub {
    private var process: Process? = null

    constructor()

    @Suppress("UNUSED_PARAMETER")
    constructor(context: Context)

    @Synchronized
    override fun start(args: Array<out String>?): ParcelFileDescriptor? {
        stop()
        val command = listOf("logcat") + args.orEmpty().toList()
        return try {
            val child = ProcessBuilder(command).redirectErrorStream(true).start()
            val pipe = ParcelFileDescriptor.createPipe()
            process = child
            Thread({
                try {
                    FileOutputStream(pipe[1].fileDescriptor).use { output ->
                        child.inputStream.use { it.copyTo(output, 16 * 1024) }
                    }
                } catch (_: Exception) {
                    // The reader closed the pipe or logcat was stopped.
                } finally {
                    runCatching { pipe[1].close() }
                    child.destroy()
                }
            }, "shizuku-logcat").apply {
                isDaemon = true
                start()
            }
            pipe[0]
        } catch (error: Exception) {
            Log.e(TAG, "Could not start logcat", error)
            null
        }
    }

    @Synchronized
    override fun stop() {
        process?.destroy()
        process = null
    }

    override fun destroy() {
        stop()
        System.exit(0)
    }

    companion object {
        private const val TAG = "LogcatUserService"
    }
}
