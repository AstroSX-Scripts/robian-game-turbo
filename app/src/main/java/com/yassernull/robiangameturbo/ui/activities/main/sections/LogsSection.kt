// The Logs section of the game settings: every saved session, each with Share
package com.yassernull.robiangameturbo.ui.activities.main.sections

import android.app.Activity
import android.content.Context
import android.content.ContextWrapper
import android.text.format.DateUtils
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
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.virtual.VirtualSessionLog
import com.yassernull.robiangameturbo.core.virtual.shareSessionLog
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/** A saved session with the game's name, read off the main thread. */
private class LogRow(val session: VirtualSessionLog.SavedSession, val game: String)

/**
 * Every saved session log, newest first, one row each with its game and when
 * it started. Tapping a row shows its Share button, which sends the session's
 * zip through the share sheet.
 */
@Composable
internal fun logsSection() {
    val context = LocalContext.current
    val rows by produceState<List<LogRow>?>(null) {
        value = withContext(Dispatchers.IO) {
            VirtualSessionLog.savedSessions(context).map { LogRow(it, gameName(context, it.packageName)) }
        }
    }
    var open by remember { mutableStateOf<Long?>(null) }
    val list = rows ?: return
    if (list.isEmpty()) {
        Text(
            stringResource(R.string.logs_empty),
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(16.dp),
        )
        return
    }
    list.forEach { row ->
        val startedAt = row.session.startedAt
        Column(Modifier.fillMaxWidth()) {
            ListItem(
                headlineContent = { Text(row.game) },
                supportingContent = {
                    Text(DateUtils.formatDateTime(context, startedAt, DateUtils.FORMAT_SHOW_DATE or DateUtils.FORMAT_SHOW_TIME))
                },
                leadingContent = { Icon(Icons.Default.Description, contentDescription = null) },
                modifier = Modifier.clickable { open = if (open == startedAt) null else startedAt },
            )
            AnimatedVisibility(open == startedAt, enter = expandVertically() + fadeIn(), exit = shrinkVertically() + fadeOut()) {
                OutlinedButton(
                    onClick = { context.findActivity()?.let { shareSessionLog(it, row.session) } },
                    modifier = Modifier.padding(start = 16.dp, end = 16.dp, bottom = 8.dp),
                ) {
                    Icon(Icons.Default.Share, contentDescription = null, modifier = Modifier.padding(end = 8.dp))
                    Text(stringResource(R.string.action_share))
                }
            }
        }
    }
}

private fun gameName(context: Context, packageName: String): String = runCatching {
    val manager = context.packageManager
    manager.getApplicationLabel(manager.getApplicationInfo(packageName, 0)).toString()
}.getOrDefault(packageName)

private tailrec fun Context.findActivity(): Activity? = when (this) {
    is Activity -> this
    is ContextWrapper -> baseContext.findActivity()
    else -> null
}
