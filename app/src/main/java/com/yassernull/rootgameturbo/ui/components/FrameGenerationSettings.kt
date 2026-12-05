package com.yassernull.rootgameturbo.ui.components

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.FilterChip
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.rootgameturbo.R
import kotlin.math.roundToInt

// Frame Generation v2 takes any multiplier from 1 (off) to 8; beyond that the
// in-between frames cost more than they show.
private const val VIRTUAL_MAX_LEVEL = 8

@Composable
fun frameGenerationSettings(
    values: Map<String, String>,
    virtualMode: Boolean,
    enabled: Boolean = true,
    onSettingChange: (String, String) -> Unit,
) {
    val enabledKey = if (virtualMode) "VIRTUAL_FRAMEGEN_X2" else "NULL_FG"
    val levelKey = if (virtualMode) "VIRTUAL_FRAMEGEN_LEVEL" else "FRAMEGEN_LEVEL"
    val backend = values["FRAMEGEN_BACKEND"].orEmpty()
    val maxLevel = if (virtualMode) VIRTUAL_MAX_LEVEL else 16
    val savedLevel = values[levelKey].orEmpty().removePrefix("x").toIntOrNull()
    val configuredLevel = when {
        savedLevel == null || savedLevel < 1 -> 2
        virtualMode -> savedLevel.coerceAtMost(maxLevel)
        savedLevel <= maxLevel -> savedLevel
        else -> 2
    }
    var generationEnabled by remember(virtualMode, values[enabledKey], backend, values[levelKey]) {
        mutableStateOf(values[enabledKey].toBoolean() || (!virtualMode && configuredLevel > 1 && !backend.equals("Off", true)))
    }
    var level by remember(virtualMode, values[levelKey]) {
        mutableIntStateOf(configuredLevel)
    }
    fun saveRootGenerator(active: Boolean, selectedLevel: Int) {
        onSettingChange("FRAMEGEN_LEVEL", "x$selectedLevel")
        if (active && selectedLevel == 2) {
            onSettingChange("FRAMEGEN_BACKEND", "Off")
            onSettingChange("NULL_FG", "true")
        } else if (active) {
            onSettingChange("NULL_FG", "false")
            onSettingChange("FRAMEGEN_BACKEND", "LSFG")
        } else {
            onSettingChange("NULL_FG", "false")
            onSettingChange("FRAMEGEN_BACKEND", "Off")
        }
    }
    Column(Modifier.fillMaxWidth().padding(vertical = 8.dp)) {
        Text(
            stringResource(R.string.frame_generation_title),
            style = MaterialTheme.typography.titleLarge,
            color = MaterialTheme.colorScheme.primary,
        )
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Text(stringResource(R.string.frame_generation_enable), modifier = Modifier.weight(1f))
            Switch(
                checked = generationEnabled,
                enabled = enabled,
                onCheckedChange = {
                    generationEnabled = it
                    if (virtualMode) onSettingChange(enabledKey, it.toString()) else saveRootGenerator(it, level)
                },
            )
        }
        if (virtualMode) {
            // Shown while dragging; saved when the finger lifts.
            var sliderLevel by remember(values[levelKey]) { mutableFloatStateOf(configuredLevel.toFloat()) }
            Row(Modifier.fillMaxWidth().padding(top = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                Text(
                    stringResource(R.string.frame_generation_level),
                    style = MaterialTheme.typography.titleMedium,
                    modifier = Modifier.weight(1f),
                )
                Text("x${sliderLevel.roundToInt()}", style = MaterialTheme.typography.titleMedium)
            }
            Slider(
                value = sliderLevel,
                onValueChange = { sliderLevel = it.roundToInt().toFloat() },
                onValueChangeFinished = {
                    level = sliderLevel.roundToInt()
                    onSettingChange(levelKey, level.toString())
                },
                valueRange = 1f..VIRTUAL_MAX_LEVEL.toFloat(),
                steps = VIRTUAL_MAX_LEVEL - 2,
                enabled = enabled,
            )
        } else {
            Text(stringResource(R.string.frame_generation_level), style = MaterialTheme.typography.titleMedium, modifier = Modifier.padding(top = 8.dp))
        }
        if (!virtualMode) {
            for (choices in listOf(listOf(2, 4), listOf(8, 16))) {
                Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                    for (choice in choices) {
                        FilterChip(
                            selected = level == choice,
                            onClick = {
                                level = choice
                                saveRootGenerator(generationEnabled, choice)
                            },
                            label = { Text("x$choice") },
                            enabled = enabled,
                            modifier = Modifier.padding(end = 8.dp),
                        )
                    }
                }
            }
        }
        if (virtualMode) {
            Text(
                "Frame Generation v2",
                style = MaterialTheme.typography.titleMedium,
                modifier = Modifier.padding(top = 8.dp),
            )
            Text(
                "GPU optical flow with occlusion-aware interpolation, based on AMD FidelityFX frame interpolation.",
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
        Text(
            stringResource(if (virtualMode) R.string.frame_generation_virtual_note else R.string.frame_generation_nullfg_note),
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}
