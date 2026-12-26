// Logs & debug of a patched game's own menu: the parts it can turn off and its saved logs
package com.yassernull.robiangameturbo.ui.components

import android.content.ContentValues
import android.content.Context
import android.content.Intent
import android.os.Build
import android.provider.MediaStore
import android.text.format.DateUtils
import android.text.format.Formatter
import android.util.Log
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Description
import androidx.compose.material.icons.filled.Share
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import java.io.File

// The switches robian.embed.Switches reads when the game starts: a file of each name turns its part off.
private val patchedParts = listOf(
    Triple("off_engine", R.string.patched_engine, R.string.patched_engine_summary),
    Triple("off_touches", R.string.patched_touches, R.string.patched_touches_summary),
    Triple("off_logs", R.string.settings_session_logs, R.string.patched_logs_summary),
)

// The game's own copy of the text of a shared log, when the media store cannot take the file.
private const val SHARED_TEXT_BYTES = 256 * 1024

/**
 * What a patched game can turn off, each from its next start, then the logs
 * it recorded (robian.embed.SessionLog), each with Share.
 */
@Composable
internal fun patchedDebugSettings() {
    val context = LocalContext.current
    // The game's files/robian: the menu's context (ArchiveContext) keeps its own files there already.
    val folder = context.filesDir.let { if (it.name == "robian") it else File(it, "robian") }
    var off by remember { mutableStateOf(patchedParts.map { it.first }.filter { File(folder, it).exists() }.toSet()) }
    Text(
        stringResource(R.string.settings_injection_summary),
        style = MaterialTheme.typography.bodyMedium,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
        modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
    )
    for ((name, title, summary) in patchedParts) {
        ListItem(
            headlineContent = { Text(stringResource(title)) },
            supportingContent = { Text(stringResource(summary)) },
            trailingContent = {
                Switch(checked = name !in off, onCheckedChange = { on ->
                    val flag = File(folder, name)
                    runCatching {
                        if (on) {
                            flag.delete()
                        } else {
                            folder.mkdirs()
                            flag.createNewFile()
                        }
                    }
                    off = if (flag.exists()) off + name else off - name
                })
            },
        )
    }
    Text(stringResource(R.string.section_logs), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(vertical = 8.dp))
    val logs = remember { File(folder, "logs").listFiles { file -> file.name.endsWith(".log") }.orEmpty().sortedByDescending { it.name } }
    if (logs.isEmpty()) {
        Text(
            stringResource(R.string.patched_logs_empty),
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(16.dp),
        )
        return
    }
    var open by remember { mutableStateOf<String?>(null) }
    logs.forEach { log ->
        val startedAt = log.name.removeSuffix(".log").toLongOrNull() ?: log.lastModified()
        Column(Modifier.fillMaxWidth()) {
            ListItem(
                headlineContent = { Text(DateUtils.formatDateTime(context, startedAt, DateUtils.FORMAT_SHOW_DATE or DateUtils.FORMAT_SHOW_TIME)) },
                supportingContent = { Text(Formatter.formatShortFileSize(context, log.length())) },
                leadingContent = { Icon(Icons.Default.Description, contentDescription = null) },
                modifier = Modifier.clickable { open = if (open == log.name) null else log.name },
            )
            AnimatedVisibility(open == log.name, enter = expandVertically() + fadeIn(), exit = shrinkVertically() + fadeOut()) {
                OutlinedButton(onClick = { shareLog(context, log, startedAt) }, modifier = Modifier.padding(start = 16.dp, end = 16.dp, bottom = 8.dp)) {
                    Icon(Icons.Default.Share, contentDescription = null, modifier = Modifier.padding(end = 8.dp))
                    Text(stringResource(R.string.action_share))
                }
            }
        }
    }
}

/**
 * Shares [log] through the share sheet. The game has no provider for its own
 * files, so the log is copied to Download through the media store first; before
 * Android 10, its last part goes as text.
 */
private fun shareLog(context: Context, log: File, startedAt: Long) {
    val send = Intent(Intent.ACTION_SEND).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
    runCatching {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            val values = ContentValues().apply {
                put(MediaStore.MediaColumns.DISPLAY_NAME, "${context.packageName}_$startedAt.log")
                put(MediaStore.MediaColumns.MIME_TYPE, "text/plain")
            }
            val copy = context.contentResolver.insert(MediaStore.Downloads.EXTERNAL_CONTENT_URI, values) ?: error("no copy")
            context.contentResolver.openOutputStream(copy)?.use { out -> log.inputStream().use { it.copyTo(out) } }
            send.setType("text/plain").putExtra(Intent.EXTRA_STREAM, copy).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        } else {
            val bytes = log.readBytes()
            val text = String(bytes, (bytes.size - SHARED_TEXT_BYTES).coerceAtLeast(0), bytes.size.coerceAtMost(SHARED_TEXT_BYTES))
            send.setType("text/plain").putExtra(Intent.EXTRA_TEXT, text)
        }
        context.startActivity(Intent.createChooser(send, null).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
    }.onFailure { Log.w("PatchedLogs", "The log cannot be shared", it) }
}
