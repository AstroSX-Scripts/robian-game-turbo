// The game being patched. It goes on when its screen is left
package com.yassernull.robiangameturbo.patch

import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import android.util.Log
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.yassernull.robiangameturbo.R
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.job
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File
import java.io.IOException

private const val TAG = "PatchJob"
private const val SPARE_BYTES = 128L shl 20

internal sealed interface PatchState {
    data object Idle : PatchState

    /** [progress] from 0 to 1, or null while it is not known. */
    data class Working(val name: String, val title: Int, val progress: Float? = null) : PatchState
    data class Done(val name: String, val game: PatchedGame) : PatchState
    data class Failed(val error: Throwable) : PatchState
}

internal object PatchJob {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private var job: Job? = null

    var state by mutableStateOf<PatchState>(PatchState.Idle)
        private set

    // Not the cache: Android may empty that to make room for the very game being installed.
    private fun folder(context: Context) = File(context.noBackupFilesDir, "apk_patch")

    fun start(context: Context, source: Uri, sign: Boolean) {
        val app = context.applicationContext
        val before = job
        job = scope.launch {
            val own = coroutineContext.job
            before?.cancel()
            before?.join()
            var name = ""
            state = PatchState.Working(name, PatchStep.COPYING.title)
            state = try {
                val game = withContext(Dispatchers.IO) {
                    val alive = { ensureActive() }
                    fun show(title: Int, progress: Float? = null) = post(own, PatchState.Working(name, title, progress))
                    val work = folder(app)
                    work.deleteRecursively()
                    if (!work.mkdirs()) throw IOException("Cannot create $work")
                    val (shown, size) = describe(app, source)
                    name = shown
                    checkSpace(work, size)
                    val copy = File(work, "game")
                    show(PatchStep.COPYING.title)
                    val input = app.contentResolver.openInputStream(source) ?: throw IOException("Cannot open the file")
                    input.use { from ->
                        copy.outputStream().use { to ->
                            from.copyWhile(to, alive) { if (size > 0) show(PatchStep.COPYING.title, (it.toFloat() / size).coerceAtMost(1f)) }
                        }
                    }
                    // A split game is copied out of its archive as well.
                    checkSpace(work, copy.length(), if (GameArchive.apks(copy).isEmpty()) 1 else 3)
                    fun asset(path: String) = app.assets.open("patch/$path").use { it.readBytes() }
                    val parts = PatchParts({ asset("classes.dex") }, { asset("$it/librgt_embed.so") }, File(app.applicationInfo.sourceDir))
                    GamePatcher(parts, work, alive) { show(it.title) }.patch(copy, if (sign) ApkKey.of(File(app.filesDir, "patched_games.key")) else null)
                }
                PatchState.Done(name, game)
            } catch (error: CancellationException) {
                withContext(NonCancellable + Dispatchers.IO) { folder(app).deleteRecursively() }
                state = PatchState.Idle
                throw error
            } catch (error: Throwable) {
                Log.e(TAG, "The game cannot be patched", error)
                withContext(Dispatchers.IO) { folder(app).deleteRecursively() }
                PatchState.Failed(error)
            }
        }
    }

    /** Stops what is being done, or forgets the finished game and its files. */
    fun reset(context: Context) {
        val app = context.applicationContext
        val before = job
        before?.cancel()
        job = scope.launch {
            before?.join()
            withContext(Dispatchers.IO) { folder(app).deleteRecursively() }
            state = PatchState.Idle
        }
    }

    fun message(context: Context, error: Throwable): String = if (error is PatchException) {
        context.getString(error.reason, *error.details)
    } else {
        context.getString(R.string.patch_error_other, error.message ?: error.javaClass.simpleName)
    }

    // Steps of a job that was stopped come too late to be shown.
    private fun post(from: Job, working: PatchState.Working) {
        scope.launch { if (from.isActive && state is PatchState.Working) state = working }
    }

    private fun checkSpace(folder: File, size: Long, copies: Int = 2) {
        val needed = size * copies + SPARE_BYTES
        val free = folder.usableSpace
        if (size > 0 && free < needed) throw PatchException(R.string.patch_error_space, needed shr 20, free shr 20)
    }

    /** The file's name, and its size or 0. */
    private fun describe(context: Context, source: Uri): Pair<String, Long> {
        context.contentResolver.query(source, arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE), null, null, null)?.use { row ->
            if (row.moveToFirst()) return (row.getString(0) ?: "game.apk") to (if (row.isNull(1)) 0L else row.getLong(1))
        }
        return (source.lastPathSegment?.substringAfterLast('/') ?: "game.apk") to 0L
    }
}
