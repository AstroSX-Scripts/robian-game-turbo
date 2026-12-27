// Logs & debug of one game, in every environment: the parts it can turn off and its saved logs
package com.yassernull.robiangameturbo.ui.components

import android.content.Context
import android.content.Intent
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
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import androidx.core.content.FileProvider
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.files.GameFiles
import com.yassernull.robiangameturbo.core.files.GameLog
import java.io.ByteArrayOutputStream
import java.io.File
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

// The parts the engine reads when the game starts, each by a file of its name: an off_ file
// turns its part off, an on_ file turns it on.
private val gameParts = listOf(
    Triple("off_engine", R.string.game_engine, R.string.game_engine_summary),
    Triple("off_touches", R.string.game_touches, R.string.game_touches_summary),
    Triple("on_logs", R.string.settings_session_logs, R.string.settings_session_logs_summary),
)

// The game's own copy of the text of a shared log, when the media store cannot take the file.
private const val SHARED_TEXT_BYTES = 256 * 1024

/**
 * What a game can turn off, each from its next start, then the logs it recorded
 * (engine::startSessionLog), each with Share.
 */
@Composable
internal fun gameDebugSettings(files: GameFiles) {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    var flags by remember { mutableStateOf(emptySet<String>()) }
    var logs by remember { mutableStateOf<List<GameLog>?>(null) }
    LaunchedEffect(files) {
        val (parts, saved) = withContext(Dispatchers.IO) {
            runCatching { gameParts.map { it.first }.filter(files::isSet).toSet() to files.logs() }
                .getOrDefault(emptySet<String>() to emptyList())
        }
        flags = parts
        logs = saved
    }
    Text(
        stringResource(R.string.settings_injection_summary),
        style = MaterialTheme.typography.bodyMedium,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
        modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
    )
    for ((name, title, summary) in gameParts) {
        ListItem(
            colors = clearListItem(),
            headlineContent = { Text(stringResource(title)) },
            supportingContent = { Text(stringResource(summary)) },
            trailingContent = {
                Switch(checked = (name in flags) == name.startsWith("on_"), onCheckedChange = { on ->
                    scope.launch {
                        val now = withContext(Dispatchers.IO) {
                            runCatching {
                                files.set(name, on == name.startsWith("on_"))
                                files.isSet(name)
                            }.getOrDefault(name in flags)
                        }
                        flags = if (now) flags + name else flags - name
                    }
                })
            },
        )
    }
    Text(stringResource(R.string.section_logs), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(vertical = 8.dp))
    val saved = logs ?: return
    if (saved.isEmpty()) {
        Text(
            stringResource(R.string.game_logs_empty),
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(16.dp),
        )
        return
    }
    var open by remember { mutableStateOf<String?>(null) }
    saved.forEach { log ->
        Column(Modifier.fillMaxWidth()) {
            ListItem(
                colors = clearListItem(),
                headlineContent = { Text(DateUtils.formatDateTime(context, log.startedAt, DateUtils.FORMAT_SHOW_DATE or DateUtils.FORMAT_SHOW_TIME)) },
                supportingContent = { Text(Formatter.formatShortFileSize(context, log.bytes)) },
                leadingContent = { Icon(Icons.Default.Description, contentDescription = null) },
                modifier = Modifier.clickable { open = if (open == log.name) null else log.name },
            )
            AnimatedVisibility(open == log.name, enter = expandVertically() + fadeIn(), exit = shrinkVertically() + fadeOut()) {
                OutlinedButton(
                    onClick = { scope.launch(Dispatchers.IO) { shareLog(context, files, log) } },
                    modifier = Modifier.padding(start = 16.dp, end = 16.dp, bottom = 8.dp),
                ) {
                    Icon(Icons.Default.Share, contentDescription = null, modifier = Modifier.padding(end = 8.dp))
                    Text(stringResource(R.string.action_share))
                }
            }
        }
    }
}

/**
 * Shares [log] through the share sheet. In the app, the log is copied into its
 * cache and shared through its file provider; a patched game has no provider,
 * so there its last part goes as text. Nothing is written to shared storage.
 */
private fun shareLog(context: Context, files: GameFiles, log: GameLog) {
    val send = Intent(Intent.ACTION_SEND).setType("text/plain").addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
    runCatching {
        val authority = "${context.packageName}.diagnostics"
        if (context.packageManager.resolveContentProvider(authority, 0) != null) {
            val folder = File(context.cacheDir, "diagnostics").apply { mkdirs() }
            val copy = File(folder, "${log.startedAt}.log")
            copy.outputStream().use { out -> files.copyLog(log, out) }
            val uri = FileProvider.getUriForFile(context, authority, copy)
            send.putExtra(Intent.EXTRA_STREAM, uri).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        } else {
            val bytes = ByteArrayOutputStream().also { files.copyLog(log, it) }.toByteArray()
            val text = String(bytes, (bytes.size - SHARED_TEXT_BYTES).coerceAtLeast(0), bytes.size.coerceAtMost(SHARED_TEXT_BYTES))
            send.putExtra(Intent.EXTRA_TEXT, text)
        }
        context.startActivity(Intent.createChooser(send, null).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
    }.onFailure { Log.w("GameLogs", "The log cannot be shared", it) }
}
