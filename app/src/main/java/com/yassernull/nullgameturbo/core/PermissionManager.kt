package com.yassernull.nullgameturbo.core

import android.content.Context
import java.io.InputStream

object PermissionManager {
    // Where the root manager (Magisk, KernelSU or APatch) keeps the app's root module.
    private const val ROOT_MODULE_DIR = "/data/adb/modules/zygisk-next-module-test"

    fun isRootAvailable(): Boolean = try {
        ProcessBuilder("which", "su").start().waitFor() == 0
    } catch (_: Exception) {
        false
    }

    // True when the root module is installed and not turned off. Asks for root, so call it off the main thread.
    fun isRootModuleEnabled(): Boolean = try {
        ProcessBuilder("su", "-c", "test -d $ROOT_MODULE_DIR && test ! -f $ROOT_MODULE_DIR/disable").start().waitFor() == 0
    } catch (_: Exception) {
        false
    }

    fun preferredAvailableMethod(): String = if (isRootAvailable()) "root" else "none"

    fun activate(method: String, onResult: ((Boolean) -> Unit)? = null): Boolean {
        if (method != "root") return false
        if (onResult == null) return requestRoot()
        Thread { onResult(requestRoot()) }.start()
        return false
    }

    fun sanitizeSavedMethod(context: Context): String {
        val settings = Preferences.getSettings(context)
        if (settings.permission == "root" && isRootAvailable()) return "root"
        if (settings.permission != "none") Preferences.saveSettings(context, settings.copy(permission = "none"))
        return "none"
    }

    private fun requestRoot(): Boolean = try {
        val process = ProcessBuilder("su", "-c", "id").redirectErrorStream(true).start()
        process.inputStream.bufferedReader().readText()
        process.waitFor() == 0
    } catch (_: Exception) {
        false
    }

    fun startLogcat(context: Context): LogcatHandle? {
        val command = Preferences.getSettings(context).logcatCommand.ifBlank { Preferences.DEFAULT_LOGCAT_COMMAND }
        val root = Preferences.getSettings(context).permission == "root"
        return try {
            val process = if (root) ProcessBuilder("su", "-c", command) else ProcessBuilder("sh", "-c", command)
            val p = process.redirectErrorStream(true).start()
            LogcatHandle(p.inputStream, p)
        } catch (_: Exception) {
            null
        }
    }

    fun clearLogcat(context: Context) {
        try {
            val command = if (Preferences.getSettings(context).permission == "root") arrayOf("su", "-c", "logcat -c") else arrayOf("sh", "-c", "logcat -c")
            ProcessBuilder(*command).redirectErrorStream(true).start().waitFor()
        } catch (_: Exception) { }
    }

    class LogcatHandle(val inputStream: InputStream, private val process: Process?) {
        fun destroy() {
            process?.destroy()
        }
    }
}
