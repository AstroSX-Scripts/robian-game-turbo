// What a game records in its log, in the app and in the in-game menu
package com.yassernull.robiangameturbo.ui.components

import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import com.yassernull.robiangameturbo.R

// The game's drawing calls (engine/renderlog), read when the game starts: "true" or absent.
internal const val RENDER_LOG_KEY = "VIRTUAL_RENDER_LOG"
private const val BLUR_LOG_KEY = "VIRTUAL_BLUR_LOG"

/** The blur log has nothing to record while motion blur is off. */
@Composable
internal fun recordingSwitches(values: Map<String, String>, enabled: Boolean = true, onSettingChange: (String, String) -> Unit) {
    switchRow(
        stringResource(R.string.blur_log),
        values[BLUR_LOG_KEY].toBoolean(),
        enabled = enabled && values["VIRTUAL_MOTION_BLUR"].toBoolean(),
    ) { onSettingChange(BLUR_LOG_KEY, it.toString()) }
    switchRow(
        stringResource(R.string.render_log),
        values[RENDER_LOG_KEY].toBoolean(),
        enabled = enabled,
    ) { onSettingChange(RENDER_LOG_KEY, it.toString()) }
    settingNote(stringResource(R.string.render_log_note))
}
