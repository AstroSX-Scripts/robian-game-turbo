package com.yassernull.rootgameturbo.ui.components

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.wrapContentSize
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.ArrowDropDown
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Slider
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.yassernull.rootgameturbo.core.AntiAliasing
import com.yassernull.rootgameturbo.core.Fxaa
import kotlin.math.roundToInt

/**
 * Post-process anti-aliasing: a dropdown for Off, FXAA or SMAA, and the
 * settings of the one chosen. Changes apply while the game runs.
 */
@Composable
fun antiAliasingSettings(
    values: Map<String, String>,
    enabled: Boolean = true,
    onSettingChange: (String, String) -> Unit,
) {
    val stored = AntiAliasing.mode(values)
    var mode by remember(stored) { mutableStateOf(stored) }
    var expanded by remember { mutableStateOf(false) }
    Column(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Column(Modifier.weight(1f).clickable(enabled = enabled) { expanded = true }.padding(vertical = 4.dp)) {
                Text("Anti-Aliasing", style = MaterialTheme.typography.titleMedium)
                Text(mode, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.primary)
            }
            Box(Modifier.wrapContentSize(Alignment.TopEnd)) {
                IconButton(onClick = { expanded = true }, enabled = enabled) {
                    Icon(Icons.Default.ArrowDropDown, contentDescription = "Select anti-aliasing")
                }
                DropdownMenu(expanded = expanded, onDismissRequest = { expanded = false }) {
                    AntiAliasing.options.forEachIndexed { index, option ->
                        val selected = option == mode
                        DropdownMenuItem(
                            modifier = if (selected) Modifier.background(MaterialTheme.colorScheme.secondaryContainer) else Modifier,
                            text = {
                                Text(
                                    option,
                                    color = if (selected) MaterialTheme.colorScheme.onSecondaryContainer else MaterialTheme.colorScheme.onSurface,
                                )
                            },
                            onClick = {
                                expanded = false
                                if (option != mode) {
                                    mode = option
                                    onSettingChange(AntiAliasing.KEY, option)
                                }
                            },
                        )
                        if (index == 0) HorizontalDivider()
                    }
                }
            }
        }
        Text(
            AntiAliasing.description(mode) +
                if (mode != AntiAliasing.OFF) " Runs before the upscaler when upscaling is on." else "",
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        AnimatedVisibility(visible = mode == AntiAliasing.FXAA) {
            Column(Modifier.fillMaxWidth()) {
                percentSlider(
                    label = "Strength",
                    description = "How much fine detail like thin lines and foliage is smoothed.",
                    storedValue = Fxaa.strength(values[Fxaa.STRENGTH_KEY]),
                    enabled = enabled,
                ) { onSettingChange(Fxaa.STRENGTH_KEY, it.toString()) }
                percentSlider(
                    label = "Precision",
                    description = "Higher catches fainter and longer edges; slightly slower.",
                    storedValue = Fxaa.precision(values[Fxaa.PRECISION_KEY]),
                    enabled = enabled,
                ) { onSettingChange(Fxaa.PRECISION_KEY, it.toString()) }
            }
        }
        AnimatedVisibility(visible = mode == AntiAliasing.SMAA) {
            smaaQualitySelector(values[AntiAliasing.SMAA_QUALITY_KEY], enabled) {
                onSettingChange(AntiAliasing.SMAA_QUALITY_KEY, it)
            }
        }
    }
}

@Composable
private fun smaaQualitySelector(storedValue: String?, enabled: Boolean, onValueChange: (String) -> Unit) {
    val stored = AntiAliasing.smaaQuality(storedValue)
    var quality by remember(stored) { mutableStateOf(stored) }
    Column(Modifier.fillMaxWidth().padding(top = 6.dp)) {
        Text("Quality", style = MaterialTheme.typography.bodyMedium)
        SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
            AntiAliasing.smaaQualities.forEachIndexed { index, option ->
                SegmentedButton(
                    selected = option == quality,
                    onClick = {
                        if (option != quality) {
                            quality = option
                            onValueChange(option)
                        }
                    },
                    shape = SegmentedButtonDefaults.itemShape(index, AntiAliasing.smaaQualities.size),
                    enabled = enabled,
                    label = { Text(option, maxLines = 1) },
                )
            }
        }
        Text(
            AntiAliasing.smaaQualityDescription(quality),
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}

@Composable
private fun percentSlider(
    label: String,
    description: String,
    storedValue: Int,
    enabled: Boolean,
    onValueChange: (Int) -> Unit,
) {
    var value by remember(storedValue) { mutableFloatStateOf(storedValue.toFloat()) }
    Column(Modifier.fillMaxWidth().padding(top = 6.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(label, style = MaterialTheme.typography.bodyMedium, modifier = Modifier.weight(1f))
            Text("${value.roundToInt()}%", style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.primary)
        }
        Slider(
            value = value,
            onValueChange = { value = it },
            onValueChangeFinished = {
                val percent = value.roundToInt().coerceIn(0, 100)
                if (percent != storedValue) onValueChange(percent)
            },
            valueRange = 0f..100f,
            enabled = enabled,
        )
        Text(description, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
}
