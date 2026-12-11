package com.yassernull.rootgameturbo.ui.components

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
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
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
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.rootgameturbo.R
import kotlin.math.roundToInt

// Frame Generation v2 takes any multiplier from 1 (off) to 16.
private const val VIRTUAL_MAX_LEVEL = 16

// Max generated fps: the most frames a second, real and generated together.
// Slider positions: 0 = Default (120), 1..22 = 30..240 in steps of 10, 23 = Max
// (no cap). Saved as "0", the number, or "max".
private const val CAP_KEY = "VIRTUAL_FRAMEGEN_MAX_FPS"
private const val CAP_MAX_POSITION = 23

// Frame generation mode, applied live by the running game (FrameGenV2
// setMode): saved as one of these values, absent = quality.
private const val MODE_KEY = "VIRTUAL_FRAMEGEN_MODE"
private val MODES = listOf(
    "quality" to R.string.frame_generation_mode_quality,
    "balanced" to R.string.frame_generation_mode_balanced,
    "performance" to R.string.frame_generation_mode_performance,
    "gamefirst" to R.string.frame_generation_mode_game_first,
)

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
    enabled: Boolean = true,
    onSettingChange: (String, String) -> Unit,
) {
    val enabledKey = "VIRTUAL_FRAMEGEN_X2"
    val levelKey = "VIRTUAL_FRAMEGEN_LEVEL"
    val configuredLevel = (values[levelKey].orEmpty().removePrefix("x").toIntOrNull() ?: 2).coerceIn(1, VIRTUAL_MAX_LEVEL)
    var generationEnabled by remember(values[enabledKey]) { mutableStateOf(values[enabledKey].toBoolean()) }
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
                    onSettingChange(enabledKey, it.toString())
                },
            )
        }
        frameGenerationMode(values[MODE_KEY], enabled, onSettingChange)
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
            onValueChangeFinished = { onSettingChange(levelKey, sliderLevel.roundToInt().toString()) },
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
        Text(
            stringResource(R.string.frame_generation_virtual_note),
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}

@Composable
private fun frameGenerationMode(
    saved: String?,
    enabled: Boolean,
    onSettingChange: (String, String) -> Unit,
) {
    var mode by remember(saved) { mutableStateOf(MODES.firstOrNull { it.first == saved }?.first ?: MODES.first().first) }
    var expanded by remember { mutableStateOf(false) }
    val label = MODES.first { it.first == mode }.second
    Row(Modifier.fillMaxWidth().padding(top = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        Column(Modifier.weight(1f).clickable(enabled = enabled) { expanded = true }.padding(vertical = 4.dp)) {
            Text(stringResource(R.string.frame_generation_mode), style = MaterialTheme.typography.titleMedium)
            Text(stringResource(label), style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.primary)
        }
        Box(Modifier.wrapContentSize(Alignment.TopEnd)) {
            IconButton(onClick = { expanded = true }, enabled = enabled) {
                Icon(Icons.Default.ArrowDropDown, contentDescription = stringResource(R.string.frame_generation_mode))
            }
            DropdownMenu(expanded = expanded, onDismissRequest = { expanded = false }) {
                MODES.forEach { (value, name) ->
                    val selected = value == mode
                    DropdownMenuItem(
                        modifier = if (selected) Modifier.background(MaterialTheme.colorScheme.secondaryContainer) else Modifier,
                        text = {
                            Text(
                                stringResource(name),
                                color = if (selected) MaterialTheme.colorScheme.onSecondaryContainer else MaterialTheme.colorScheme.onSurface,
                            )
                        },
                        onClick = {
                            expanded = false
                            if (value != mode) {
                                mode = value
                                onSettingChange(MODE_KEY, value)
                            }
                        },
                    )
                }
            }
        }
    }
    Text(
        stringResource(R.string.frame_generation_mode_note),
        style = MaterialTheme.typography.bodySmall,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
    )
}
