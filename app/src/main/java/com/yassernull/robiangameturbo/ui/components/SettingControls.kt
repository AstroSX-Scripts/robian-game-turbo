// Controls the settings are built from: a slider over named stops and a full-width row of choices
package com.yassernull.robiangameturbo.ui.components

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Edit
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.ListItemColors
import androidx.compose.material3.ListItemDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Slider
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import kotlin.math.roundToInt

/** A list item without a background of its own: it shows on the screens and on the see-through in-game menu. */
@Composable
internal fun clearListItem(): ListItemColors = ListItemDefaults.colors(containerColor = Color.Transparent)

/** Buttons side by side that share the whole width; one is chosen. [labels] are shown for [options]. */
@Composable
internal fun choiceRow(
    title: String?,
    options: List<String>,
    selected: String,
    enabled: Boolean = true,
    labels: List<String> = options.map { optionLabel(it) },
    note: String = "",
    onSelect: (String) -> Unit,
) {
    var chosen by remember(selected) { mutableStateOf(selected) }
    Column(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
        title?.let { Text(it, style = MaterialTheme.typography.titleMedium) }
        SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
            options.forEachIndexed { index, option ->
                SegmentedButton(
                    selected = option == chosen,
                    onClick = {
                        if (option != chosen) {
                            chosen = option
                            onSelect(option)
                        }
                    },
                    shape = SegmentedButtonDefaults.itemShape(index, options.size),
                    modifier = Modifier.weight(1f),
                    enabled = enabled,
                    icon = {},
                    label = { Text(labels[index], maxLines = 1, overflow = TextOverflow.Ellipsis, style = MaterialTheme.typography.labelLarge) },
                )
            }
        }
        if (note.isNotEmpty()) settingNote(note)
    }
}

/** A slider over named stops. */
@Composable
internal fun stepSlider(
    title: String,
    description: String,
    options: List<String>,
    selectedIndex: Int,
    enabled: Boolean = true,
    onCustomClick: (() -> Unit)? = null,
    onValueChange: (String) -> Unit,
) {
    var position by remember(selectedIndex, options.size) { mutableFloatStateOf(selectedIndex.toFloat()) }
    val last = options.lastIndex
    val shown = options[position.roundToInt().coerceIn(0, last)]
    Column(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(title, style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
            Text(
                optionLabel(shown),
                style = MaterialTheme.typography.titleMedium,
                color = MaterialTheme.colorScheme.primary,
            )
            if (onCustomClick != null) {
                IconButton(onClick = onCustomClick, enabled = enabled) {
                    Icon(Icons.Default.Edit, contentDescription = stringResource(R.string.custom_value, title))
                }
            }
        }
        Slider(
            value = position,
            onValueChange = { position = it.roundToInt().coerceIn(0, last).toFloat() },
            onValueChangeFinished = {
                val index = position.roundToInt().coerceIn(0, last)
                if (index != selectedIndex) onValueChange(options[index])
            },
            valueRange = 0f..last.toFloat(),
            steps = (last - 1).coerceAtLeast(0),
            enabled = enabled,
        )
        if (description.isNotEmpty()) settingNote(description)
    }
}

private val DPI_STOPS = listOf(120, 160, 213, 240, 320, 400, 420, 440, 480, 560, 640)

/** The game's DPI. A custom value gets its own stop. */
@Composable
internal fun dpiSlider(
    storedValue: String,
    enabled: Boolean = true,
    onCustomClick: (() -> Unit)? = null,
    onValueChange: (String) -> Unit,
) {
    val stored = storedValue.trim().toIntOrNull()
    val options = listOf("Default") + (DPI_STOPS + listOfNotNull(stored)).distinct().sorted().map { it.toString() }
    stepSlider(
        title = stringResource(R.string.screen_dpi),
        description = "",
        options = options,
        selectedIndex = options.indexOf(stored?.toString() ?: "Default"),
        enabled = enabled,
        onCustomClick = onCustomClick,
        onValueChange = onValueChange,
    )
}

/** An on/off setting, with an icon when it has one. */
@Composable
internal fun switchRow(
    title: String,
    checked: Boolean,
    enabled: Boolean = true,
    icon: ImageVector? = null,
    note: String = "",
    onCheckedChange: (Boolean) -> Unit,
) {
    var on by remember(checked) { mutableStateOf(checked) }
    Column(Modifier.fillMaxWidth().padding(vertical = 4.dp).alpha(if (enabled) 1f else DISABLED_ALPHA)) {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            icon?.let { Icon(it, contentDescription = null, modifier = Modifier.padding(end = 12.dp)) }
            Text(title, style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
            Switch(
                checked = on,
                enabled = enabled,
                onCheckedChange = {
                    on = it
                    onCheckedChange(it)
                },
            )
        }
        if (note.isNotEmpty()) settingNote(note)
    }
}
