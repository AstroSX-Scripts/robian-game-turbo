// The session log and injection switches, shared by a game's settings and the floating menu
package com.yassernull.robiangameturbo.ui.components

import android.content.Context
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.FolderOpen
import androidx.compose.material3.Icon
import androidx.compose.material3.ListItem
import androidx.compose.material3.MaterialTheme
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
import com.yassernull.robiangameturbo.core.virtual.VirtualSessionLog
import top.niunaijun.blackbox.core.HookSwitch

// What is injected into a game, part by part, with the names and what each does.
private val hookParts = listOf(
    Triple(HookSwitch.Part.NATIVE_HOOKS, R.string.settings_native_hooks, R.string.settings_native_hooks_summary),
    Triple(HookSwitch.Part.JAVA_HOOKS, R.string.settings_java_hooks, R.string.settings_java_hooks_summary),
    Triple(HookSwitch.Part.GAME_SETTINGS, R.string.settings_game_settings, R.string.settings_game_settings_summary),
)

/** What a virtual game's session records. */
@Composable
internal fun sessionRecordingSwitches() {
    val context = LocalContext.current
    var sessions by remember { mutableStateOf(VirtualSessionLog.isLogsEnabled(context)) }
    ListItem(
        colors = clearListItem(),
        headlineContent = { Text(stringResource(R.string.settings_session_logs)) },
        supportingContent = { Text(stringResource(R.string.settings_session_logs_summary)) },
        trailingContent = {
            Switch(checked = sessions, onCheckedChange = { enabled ->
                VirtualSessionLog.setLogsEnabled(context, enabled)
                sessions = enabled
            })
        },
    )
    partSwitch(HookSwitch.Part.LOG_COPY, R.string.settings_log_copy, R.string.settings_log_copy_summary)
    partSwitch(HookSwitch.Part.CRASH_CAPTURE, R.string.settings_crash_capture, R.string.settings_crash_capture_summary)
}

/** [show] gets the log's text, as each screen shows it its own way. */
@Composable
internal fun repathLogButton(show: (String) -> Unit) {
    val context = LocalContext.current
    ListItem(
        colors = clearListItem(),
        headlineContent = { Text(stringResource(R.string.settings_repath_log)) },
        supportingContent = { Text(stringResource(R.string.settings_repath_log_summary)) },
        leadingContent = { Icon(Icons.Default.FolderOpen, null) },
        modifier = Modifier.clickable { show(VirtualSessionLog.readPathRedirectLog(context)) },
    )
}

/** How to use the switches that turn a part off. */
@Composable
internal fun injectionNote() = Text(
    stringResource(R.string.settings_injection_summary),
    style = MaterialTheme.typography.bodyMedium,
    color = MaterialTheme.colorScheme.onSurfaceVariant,
    modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
)

/** Turn one off at a time to find which one a crash comes from. */
@Composable
internal fun hookSwitches() {
    for ((part, title, summary) in hookParts) partSwitch(part, title, summary)
}

@Composable
private fun partSwitch(part: HookSwitch.Part, title: Int, summary: Int) {
    val context = LocalContext.current
    var off by remember { mutableStateOf(HookSwitch.isOff(part)) }
    ListItem(
        colors = clearListItem(),
        headlineContent = { Text(stringResource(title)) },
        supportingContent = { Text(stringResource(summary)) },
        trailingContent = {
            Switch(checked = !off, onCheckedChange = { on -> off = setPartOff(context, part, !on) })
        },
    )
}

/** Writes or removes the flag guests read at start; returns whether the part is off now on disk. */
private fun setPartOff(context: Context, part: HookSwitch.Part, off: Boolean): Boolean {
    val flag = HookSwitch.flagFile(context.filesDir, part)
    runCatching {
        if (off == part.onByDefault) {
            flag.parentFile?.mkdirs()
            flag.writeText("1")
        } else {
            flag.delete()
        }
    }
    return flag.isFile == part.onByDefault
}
