// Follows a game's settings file while a screen shows them, for changes made elsewhere
package com.yassernull.robiangameturbo.ui.components

import android.os.Build
import android.os.FileObserver
import android.os.Handler
import android.os.Looper
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.LocalContext
import com.yassernull.robiangameturbo.core.preferences.appConfigFile
import java.io.File

/**
 * A number that goes up each time the settings file of [packageName] is
 * written, by this screen or by the floating menu over the game. Settings read
 * with it as a key are read again.
 */
@Composable
internal fun rememberProfileVersion(packageName: String?): Int {
    val context = LocalContext.current
    var version by remember(packageName) { mutableIntStateOf(0) }
    DisposableEffect(packageName) {
        val dir = packageName?.let { appConfigFile(context, it).parentFile }
        if (packageName == null || dir == null) return@DisposableEffect onDispose {}
        dir.mkdirs()
        val main = Handler(Looper.getMainLooper())
        val observer = fileObserver(dir) { name -> if (name == packageName) main.post { version++ } }
        observer.startWatching()
        onDispose { observer.stopWatching() }
    }
    return version
}

// A file written in place ends with CLOSE_WRITE; one written beside it and renamed, with MOVED_TO.
private fun fileObserver(dir: File, onWritten: (String) -> Unit): FileObserver {
    val events = FileObserver.CLOSE_WRITE or FileObserver.MOVED_TO
    return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
        object : FileObserver(dir, events) {
            override fun onEvent(event: Int, path: String?) {
                path?.let(onWritten)
            }
        }
    } else {
        @Suppress("DEPRECATION")
        object : FileObserver(dir.path, events) {
            override fun onEvent(event: Int, path: String?) {
                path?.let(onWritten)
            }
        }
    }
}
