// Opening the installed game itself, with the root module's settings and menu
package com.yassernull.robiangameturbo.core.managers

import android.content.Context
import android.os.Process
import com.yassernull.robiangameturbo.core.preferences.appConfigFile
import java.io.File

internal object RootLaunch {
    /** The module takes part in this game however it is opened, not only from this app. */
    const val AUTO_START_KEY = "AUTO_START"

    // Files the module's companion renews every second while the game runs with it.
    private const val RUNNING_MS = 4_000L

    /**
     * Call right before opening [game], off the main thread. The module joins a game
     * only as its process starts, so one that already runs without it is closed.
     */
    fun prepare(context: Context, game: String) {
        val folder = File(context.filesDir, "config")
        val now = System.currentTimeMillis()
        val joined = folder.listFiles { file -> file.name.startsWith("$game.visible.") }.orEmpty().any { now - it.lastModified() in 0..RUNNING_MS }
        if (joined) return
        RootShell.run("am force-stop --user ${Process.myUid() / 100000} $game")
        folder.mkdirs()
        // The module leaves a game with no settings file alone; the menu needs it in there.
        appConfigFile(context, game).createNewFile()
        // Read by module/native/src/launch_gate.h.
        File(folder, "$game.launch").writeText("")
    }
}
