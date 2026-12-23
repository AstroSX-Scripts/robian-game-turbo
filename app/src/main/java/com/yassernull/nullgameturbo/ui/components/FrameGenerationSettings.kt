package com.yassernull.nullgameturbo.ui.components

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.expandVertically
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.shrinkVertically
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.wrapContentSize
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.ArrowDropDown
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.FilterChip
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.MutableState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.nullgameturbo.R
import kotlin.math.roundToInt

// Frame generation takes any multiplier from 1 (off) to 16.
private const val VIRTUAL_MAX_LEVEL = 16

// Max generated fps: the most frames a second, real and generated together.
// Slider positions: 0 = Default (120), 1..22 = 30..240 in steps of 10, 23 = Max
// (no cap). Saved as "0", the number, or "max".
private const val CAP_KEY = "VIRTUAL_FRAMEGEN_MAX_FPS"
internal const val CAP_MAX_POSITION = 23

// Frame generation mode, applied live by the running game (FrameGenV2
// setMode): saved as one of these values, absent = quality. Every mode keeps
// the generated frames at full resolution; a value saved by an older build
// (balanced, performance) runs as quality.
private const val MODE_KEY = "VIRTUAL_FRAMEGEN_MODE"

// Hardware motion search (FrameGenV2 setHardwareMotion): "true" or absent.
private const val HW_MOTION_KEY = "VIRTUAL_FRAMEGEN_HW_MOTION"

// Force generation (FrameGenV2 setForceGeneration): "true" or absent.
private const val FORCE_KEY = "VIRTUAL_FRAMEGEN_FORCE"

// Follow the finger (FrameGenV2 setFollowFinger): "true" or absent.
private const val FOLLOW_KEY = "VIRTUAL_FRAMEGEN_FOLLOW"

// Resolution of the generated frames (FrameGenV2 setGeneratedScale): percent
// of the window, absent = 100.
private const val SCALE_KEY = "VIRTUAL_FRAMEGEN_SCALE"
private const val SCALE_MIN = 50
private const val SCALE_STEP = 10

private class MotionOption(val key: String, val title: Int, val default: Boolean)

// Defaults must match fgv2::Switches (FrameGenV2/Switches.h): an absent key runs the engine's default.
private val MOTION_OPTIONS = listOf(
    MotionOption("VIRTUAL_FRAMEGEN_CAMERA_MODEL", R.string.frame_test_camera_model, true),
    MotionOption("VIRTUAL_FRAMEGEN_CAMERA_EDGE", R.string.frame_test_camera_edge, true),
    MotionOption("VIRTUAL_FRAMEGEN_MEDIAN", R.string.frame_test_median, true),
    MotionOption("VIRTUAL_FRAMEGEN_LOCAL_HOLD", R.string.frame_test_local_hold, true),
    MotionOption("VIRTUAL_FRAMEGEN_REAL_TIME", R.string.frame_test_real_time, false),
    MotionOption("VIRTUAL_FRAMEGEN_ONE_SIDED", R.string.frame_test_one_sided, true),
    MotionOption("VIRTUAL_FRAMEGEN_GPU_WAIT", R.string.frame_test_gpu_wait, false),
)

private val MODES = listOf(
    "quality" to R.string.frame_generation_mode_quality,
    "gamefirst" to R.string.frame_generation_mode_game_first,
)

private fun capPosition(saved: String?): Int {
    if (saved.equals("max", ignoreCase = true)) return CAP_MAX_POSITION
    val fps = saved?.toIntOrNull() ?: return 0
    if (fps <= 0) return 0
    return ((fps.coerceIn(30, 240) - 30 + 5) / 10 + 1).coerceIn(1, CAP_MAX_POSITION - 1)
}

internal fun capValue(position: Int): String = when {
    position <= 0 -> "0"
    position >= CAP_MAX_POSITION -> "max"
    else -> (30 + (position - 1) * 10).toString()
}

@Composable
fun frameGenerationSettings(
    values: Map<String, String>,
    enabled: Boolean = true,
    showMotionOptions: Boolean = false,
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
        frameGenerationToggle(
            key = HW_MOTION_KEY,
            saved = values[HW_MOTION_KEY],
            title = R.string.frame_generation_hw_motion,
            note = R.string.frame_generation_hw_motion_note,
            enabled = enabled,
            onSettingChange = onSettingChange,
        )
        frameGenerationToggle(
            key = FORCE_KEY,
            saved = values[FORCE_KEY],
            title = R.string.frame_generation_force,
            note = R.string.frame_generation_force_note,
            enabled = enabled,
            onSettingChange = onSettingChange,
        )
        if (showMotionOptions) {
            frameGenerationToggle(
                key = FOLLOW_KEY,
                saved = values[FOLLOW_KEY],
                title = R.string.frame_test_follow_finger,
                note = R.string.frame_generation_follow_note,
                enabled = enabled && generationEnabled,
                onSettingChange = onSettingChange,
            )
            // Kept outside AnimatedVisibility, which drops its state while the buttons are hidden.
            val states = remember(values) {
                MOTION_OPTIONS.map { mutableStateOf(values[it.key]?.toBoolean() ?: it.default) }
            }
            AnimatedVisibility(generationEnabled, enter = fadeIn() + expandVertically(), exit = fadeOut() + shrinkVertically()) {
                motionOptions(states, enabled, onSettingChange)
            }
        }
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
        settingNote(
            stringResource(R.string.frame_generation_max_fps_note),
        )
        var scaleSlider by remember(values[SCALE_KEY]) {
            mutableFloatStateOf((values[SCALE_KEY]?.toIntOrNull() ?: 100).coerceIn(SCALE_MIN, 100).toFloat())
        }
        val scale = (scaleSlider / SCALE_STEP).roundToInt() * SCALE_STEP
        Row(Modifier.fillMaxWidth().padding(top = 8.dp), verticalAlignment = Alignment.CenterVertically) {
            Text(
                stringResource(R.string.frame_generation_resolution),
                style = MaterialTheme.typography.titleMedium,
                modifier = Modifier.weight(1f),
            )
            Text("$scale%", style = MaterialTheme.typography.titleMedium)
        }
        Slider(
            value = scaleSlider,
            onValueChange = { scaleSlider = it },
            onValueChangeFinished = { onSettingChange(SCALE_KEY, scale.toString()) },
            valueRange = SCALE_MIN.toFloat()..100f,
            steps = (100 - SCALE_MIN) / SCALE_STEP - 1,
            enabled = enabled,
        )
        settingNote(
            stringResource(R.string.frame_generation_resolution_note),
        )
        Text(
            stringResource(R.string.frame_generation_how_it_works),
            style = MaterialTheme.typography.titleMedium,
            modifier = Modifier.padding(top = 8.dp),
        )
        settingNote(
            stringResource(R.string.frame_generation_about),
        )
        settingNote(
            stringResource(R.string.frame_generation_virtual_note),
        )
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun motionOptions(
    states: List<MutableState<Boolean>>,
    enabled: Boolean,
    onSettingChange: (String, String) -> Unit,
) {
    Column(Modifier.fillMaxWidth().padding(top = 8.dp)) {
        Text(stringResource(R.string.frame_test_motion_section), style = MaterialTheme.typography.titleMedium)
        FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            MOTION_OPTIONS.forEachIndexed { index, option ->
                var on by states[index]
                FilterChip(
                    selected = on,
                    enabled = enabled,
                    onClick = {
                        on = !on
                        onSettingChange(option.key, on.toString())
                    },
                    label = { Text(stringResource(option.title)) },
                )
            }
        }
    }
}

// A live on/off setting under frame generation, saved as "true" or "false".
@Composable
private fun frameGenerationToggle(
    key: String,
    saved: String?,
    title: Int,
    note: Int,
    enabled: Boolean,
    onSettingChange: (String, String) -> Unit,
) {
    var on by remember(saved) { mutableStateOf(saved.toBoolean()) }
    Row(Modifier.fillMaxWidth().padding(top = 8.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(stringResource(title), style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
        Switch(
            checked = on,
            enabled = enabled,
            onCheckedChange = {
                on = it
                onSettingChange(key, it.toString())
            },
        )
    }
    settingNote(stringResource(note))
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
    settingNote(
        stringResource(R.string.frame_generation_mode_note),
    )
}
