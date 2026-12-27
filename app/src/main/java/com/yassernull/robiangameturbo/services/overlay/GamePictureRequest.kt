// Asks the game for the picture behind the menu through files beside its settings
package com.yassernull.robiangameturbo.services.overlay

import android.os.FileObserver
import java.io.File

/** One request. [arrived] runs on the observer's thread. */
internal class GamePictureRequest(settings: File, val number: Int, private val arrived: (GamePictureReply) -> Unit) {
    private val answer = File(settings.parentFile, gamePictureName(settings.name))
    private val ask = File(answer.path + ".ask")

    // A renamed file is whole.
    @Suppress("DEPRECATION")
    private val observer = object : FileObserver(answer.parent, MOVED_TO) {
        override fun onEvent(event: Int, path: String?) {
            if (path != answer.name) return
            val reply = runCatching { readGamePicture(answer.readBytes()) }.getOrNull() ?: return
            if (reply.number != number) return
            answer.delete()
            arrived(reply)
        }
    }

    fun send() {
        runCatching {
            answer.parentFile?.mkdirs()
            answer.delete()
            observer.startWatching()
            val whole = File(ask.path + ".tmp")
            whole.writeText(number.toString())
            whole.renameTo(ask)
        }
    }

    fun close() {
        observer.stopWatching()
        ask.delete()
        answer.delete()
    }
}
