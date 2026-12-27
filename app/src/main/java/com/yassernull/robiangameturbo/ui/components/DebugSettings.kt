// The session log and injection switches, shared by a game's settings and the floating menu
package com.yassernull.robiangameturbo.ui.components

import android.content.Context
import android.util.Log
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

// What is injected into a virtual game, part by part, with the names and what each does.
private val hookParts = listOf(
    Triple(HookSwitch.Part.NATIVE_HOOKS, R.string.settings_native_hooks, R.string.settings_native_hooks_summary),
    Triple(HookSwitch.Part.JAVA_HOOKS, R.string.settings_java_hooks, R.string.settings_java_hooks_summary),
    Triple(HookSwitch.Part.GAME_SETTINGS, R.string.settings_game_settings, R.string.settings_game_settings_summary),
)

/** What a session of [game] records. */
@Composable
internal fun sessionRecordingSwitches(game: String) {
    partSwitch(game, HookSwitch.Part.SESSION_LOG, R.string.settings_session_logs, R.string.settings_session_logs_summary)
    partSwitch(game, HookSwitch.Part.LOG_COPY, R.string.settings_log_copy, R.string.settings_log_copy_summary)
    partSwitch(game, HookSwitch.Part.CRASH_CAPTURE, R.string.settings_crash_capture, R.string.settings_crash_capture_summary)
}

/** [show] gets the log's text, as each screen shows it its own way. */
@Composable
internal fun repathLogButton(game: String, show: (String) -> Unit) {
    val context = LocalContext.current
    ListItem(
        colors = clearListItem(),
        headlineContent = { Text(stringResource(R.string.settings_repath_log)) },
        supportingContent = { Text(stringResource(R.string.settings_repath_log_summary)) },
        leadingContent = { Icon(Icons.Default.FolderOpen, null) },
        modifier = Modifier.clickable { show(VirtualSessionLog.readPathRedirectLog(context, game)) },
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
internal fun hookSwitches(game: String) {
    for ((part, title, summary) in hookParts) partSwitch(game, part, title, summary)
}

@Composable
private fun partSwitch(game: String, part: HookSwitch.Part, title: Int, summary: Int) {
    val context = LocalContext.current
    var on by remember(game) { mutableStateOf(HookSwitch.isOn(context.filesDir, game, part)) }
    ListItem(
        colors = clearListItem(),
        headlineContent = { Text(stringResource(title)) },
        supportingContent = { Text(stringResource(summary)) },
        trailingContent = { Switch(checked = on, onCheckedChange = { on = setPart(context, game, part, it) }) },
    )
}

/** Saves the switch, which the game reads at its next start; returns what is on disk now. */
internal fun setPart(context: Context, game: String, part: HookSwitch.Part, on: Boolean): Boolean {
    runCatching {
        if (part == HookSwitch.Part.SESSION_LOG) VirtualSessionLog.setLogsEnabled(context, game, on) else HookSwitch.set(context.filesDir, game, part, on)
    }.onFailure { Log.w("HookSwitch", "$part cannot be saved for $game", it) }
    return HookSwitch.isOn(context.filesDir, game, part)
}
