// The Logs & debug switches, shared by App settings and the floating menu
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

// The parts Logs & debug can turn off, with their names and what each does.
private val injectionParts = listOf(
    Triple(HookSwitch.Part.NATIVE_HOOKS, R.string.settings_native_hooks, R.string.settings_native_hooks_summary),
    Triple(HookSwitch.Part.JAVA_HOOKS, R.string.settings_java_hooks, R.string.settings_java_hooks_summary),
    Triple(HookSwitch.Part.GAME_SETTINGS, R.string.settings_game_settings, R.string.settings_game_settings_summary),
    Triple(HookSwitch.Part.LOG_COPY, R.string.settings_log_copy, R.string.settings_log_copy_summary),
    Triple(HookSwitch.Part.CRASH_CAPTURE, R.string.settings_crash_capture, R.string.settings_crash_capture_summary),
)

/**
 * The session log switch, the repath log and the injection switches.
 * [showRepathLog] gets the log's text, as each screen shows it its own way.
 */
@Composable
internal fun debugSettings(showRepathLog: (String) -> Unit) {
    val context = LocalContext.current
    var logsEnabled by remember { mutableStateOf(VirtualSessionLog.isLogsEnabled(context)) }
    var partsOff by remember { mutableStateOf(HookSwitch.Part.entries.filter(HookSwitch::isOff).toSet()) }
    ListItem(
        colors = clearListItem(),
        headlineContent = { Text(stringResource(R.string.settings_session_logs)) },
        supportingContent = { Text(stringResource(R.string.settings_session_logs_summary)) },
        trailingContent = {
            Switch(checked = logsEnabled, onCheckedChange = { enabled ->
                VirtualSessionLog.setLogsEnabled(context, enabled)
                logsEnabled = enabled
            })
        },
    )
    ListItem(
        colors = clearListItem(),
        headlineContent = { Text(stringResource(R.string.settings_repath_log)) },
        supportingContent = { Text(stringResource(R.string.settings_repath_log_summary)) },
        leadingContent = { Icon(Icons.Default.FolderOpen, null) },
        modifier = Modifier.clickable { showRepathLog(VirtualSessionLog.readPathRedirectLog(context)) },
    )
    // What a game gets injected, part by part: turn one off at a time to
    // find which one a crash comes from.
    Text(
        stringResource(R.string.settings_injection_summary),
        style = MaterialTheme.typography.bodyMedium,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
        modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp),
    )
    for ((part, title, summary) in injectionParts) {
        ListItem(
            colors = clearListItem(),
            headlineContent = { Text(stringResource(title)) },
            supportingContent = { Text(stringResource(summary)) },
            trailingContent = {
                Switch(checked = part !in partsOff, onCheckedChange = { on ->
                    partsOff = if (setPartOff(context, part, !on)) partsOff + part else partsOff - part
                })
            },
        )
    }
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
