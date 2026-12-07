package com.yassernull.rootgameturbo.ui.components

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.rootgameturbo.R

@Composable
fun fpsCounterSettings(
    storedValue: String,
    enabled: Boolean = true,
    onValueChange: (String) -> Unit,
) = counterSwitch(R.string.fps_counter_title, R.string.fps_counter_note, storedValue, enabled, onValueChange)

@Composable
fun msCounterSettings(
    storedValue: String,
    enabled: Boolean = true,
    onValueChange: (String) -> Unit,
) = counterSwitch(R.string.ms_counter_title, R.string.ms_counter_note, storedValue, enabled, onValueChange)

@Composable
private fun counterSwitch(
    title: Int,
    note: Int,
    storedValue: String,
    enabled: Boolean,
    onValueChange: (String) -> Unit,
) {
    var checked by remember(storedValue) { mutableStateOf(storedValue.toBoolean()) }
    Column(Modifier.fillMaxWidth().padding(vertical = 8.dp)) {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Text(stringResource(title), style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
            Switch(
                checked = checked,
                enabled = enabled,
                onCheckedChange = {
                    checked = it
                    onValueChange(it.toString())
                },
            )
        }
        Text(
            stringResource(note),
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}
