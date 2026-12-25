package com.yassernull.robiangameturbo.ui.components

import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.ui.Modifier

/** False hides the explanation lines under settings, as in the in-game floating menu. */
val LocalShowSettingNotes = compositionLocalOf { true }

/** The small explanation line under a setting; hidden where [LocalShowSettingNotes] is false. */
@Composable
fun settingNote(text: String, modifier: Modifier = Modifier) {
    if (!LocalShowSettingNotes.current) return
    Text(
        text,
        style = MaterialTheme.typography.bodySmall,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
        modifier = modifier,
    )
}
