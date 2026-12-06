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

// Max generated fps: the most frames a second, real and generated together.
// Slider positions: 0 = Default (120), 1..22 = 30..240 in steps of 10, 23 = Max
// (no cap). Saved as "0", the number, or "max".
private const val CAP_KEY = "VIRTUAL_FRAMEGEN_MAX_FPS"
private const val CAP_MAX_POSITION = 23

private fun capPosition(saved: String?): Int {
    if (saved.equals("max", ignoreCase = true)) return CAP_MAX_POSITION
    val fps = saved?.toIntOrNull() ?: return 0
    if (fps <= 0) return 0
    return ((fps.coerceIn(30, 240) - 30 + 5) / 10 + 1).coerceIn(1, CAP_MAX_POSITION - 1)
}

private fun capValue(position: Int): String = when {
    position <= 0 -> "0"
    position >= CAP_MAX_POSITION -> "max"
    else -> (30 + (position - 1) * 10).toString()
}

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
            var capSlider by remember(values[CAP_KEY]) { mutableFloatStateOf(capPosition(values[CAP_KEY]).toFloat()) }
            val position = capSlider.roundToInt()
            Row(Modifier.fillMaxWidth().padding(top = 8.dp), verticalAlignment = Alignment.CenterVertically) {
                Text(
                    stringResource(R.string.frame_generation_max_fps),
                    style = MaterialTheme.typography.titleMedium,
                    modifier = Modifier.weight(1f),
                )
                Text(
                    when {
                        position <= 0 -> stringResource(R.string.frame_generation_max_fps_default)
                        position >= CAP_MAX_POSITION -> stringResource(R.string.frame_generation_max_fps_unlimited)
                        else -> capValue(position)
                    },
                    style = MaterialTheme.typography.titleMedium,
                )
            }
            Slider(
                value = capSlider,
                onValueChange = { capSlider = it.roundToInt().toFloat() },
                onValueChangeFinished = { onSettingChange(CAP_KEY, capValue(capSlider.roundToInt())) },
                valueRange = 0f..CAP_MAX_POSITION.toFloat(),
                steps = CAP_MAX_POSITION - 1,
                enabled = enabled,
            )
            Text(
                stringResource(R.string.frame_generation_max_fps_note),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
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
