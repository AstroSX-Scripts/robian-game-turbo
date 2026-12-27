// A game's files/robian folder: the parts it turns off as it starts and the logs it keeps
package com.yassernull.robiangameturbo.core.files

import com.yassernull.robiangameturbo.core.managers.RootShell
import java.io.File
import java.io.IOException
import java.io.OutputStream

/** One saved log; its name is the time its game started, in milliseconds. */
internal data class GameLog(val name: String, val bytes: Long) {
    val startedAt: Long get() = name.removeSuffix(".log").toLongOrNull() ?: 0L
}

/**
 * The folder the engine reads in a patched game and in a game the Magisk module runs: a file
 * off_engine or off_touches turns that part off, and on_game_log turns the logs on, from the game's next start, and logs
 * holds the session logs. Calls may block: make them off the main thread.
 */
internal interface GameFiles {
    fun isSet(name: String): Boolean
    fun set(name: String, present: Boolean)
    fun logs(): List<GameLog>
    fun copyLog(log: GameLog, out: OutputStream)
}

/** The folder of the game this process runs in (a patched game's own menu). */
internal data class LocalGameFiles(private val folder: File) : GameFiles {
    override fun isSet(name: String) = File(folder, name).exists()

    override fun set(name: String, present: Boolean) {
        val flag = File(folder, name)
        if (present) {
            folder.mkdirs()
            flag.createNewFile()
        } else {
            flag.delete()
        }
    }

    override fun logs() = File(folder, "logs").listFiles { file -> file.name.endsWith(".log") }.orEmpty()
        .map { GameLog(it.name, it.length()) }.sortedByDescending { it.name }

    override fun copyLog(log: GameLog, out: OutputStream) {
        File(File(folder, "logs"), log.name).inputStream().use { it.copyTo(out) }
    }
}

/**
 * The folder of a game the Magisk module runs, reached as root: the app cannot open another
 * app's files itself. Equal for one game, so a screen keyed on it reads the folder once.
 */
internal data class RootGameFiles(private val packageName: String, private val user: Int) : GameFiles {
    private val folder = "/data/user/$user/$packageName/files/robian"

    init {
        require(packageName.matches(Regex("[A-Za-z0-9_.]+"))) { "Not a package name: $packageName" }
    }

    override fun isSet(name: String) = RootShell.run("test -e '$folder/${checked(name)}'")?.isSuccess == true

    override fun set(name: String, present: Boolean) {
        val flag = "$folder/${checked(name)}"
        RootShell.run(if (present) "mkdir -p '$folder' && touch '$flag'" else "rm -f '$flag'")
    }

    override fun logs(): List<GameLog> {
        val lines = RootShell.run("for f in '$folder'/logs/*.log; do [ -f \"\$f\" ] && echo \"\${f##*/} \$(stat -c %s \"\$f\")\"; done")?.out.orEmpty()
        return lines.mapNotNull { line ->
            val (name, size) = line.split(' ').takeIf { it.size == 2 } ?: return@mapNotNull null
            GameLog(checked(name), size.toLongOrNull() ?: 0L)
        }.sortedByDescending { it.name }
    }

    override fun copyLog(log: GameLog, out: OutputStream) {
        // Through a file of the app's own: the shell gives lines, not the bytes as they are.
        val copy = File.createTempFile("game-log", null)
        try {
            val copied = RootShell.run("cat '$folder/logs/${checked(log.name)}' > '${copy.path}'")
            if (copied?.isSuccess != true) throw IOException("Cannot read the log with root")
            copy.inputStream().use { it.copyTo(out) }
        } finally {
            copy.delete()
        }
    }

    // Only the names the engine writes reach a command.
    private fun checked(name: String) = name.also { require(it.matches(Regex("[A-Za-z0-9_.]+"))) { "Not a file name: $it" } }
}
