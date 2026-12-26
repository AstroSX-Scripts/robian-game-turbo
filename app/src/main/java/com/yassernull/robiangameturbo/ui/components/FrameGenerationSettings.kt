package com.yassernull.robiangameturbo.ui.components

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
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
import com.yassernull.robiangameturbo.R
import kotlin.math.roundToInt

// Frame generation takes any multiplier from 1 (off) to 16.
private const val VIRTUAL_MAX_LEVEL = 16

// Max generated fps: the most frames a second, real and generated together.
// Saved as "0" (Default, 120), a number from 30 or "max" (no cap).
private const val CAP_KEY = "VIRTUAL_FRAMEGEN_MAX_FPS"
private const val CAP_MIN = 30

// Frame generation mode, applied live by the running game (FrameGen
// setMode): saved as one of these values, absent = quality. Every mode keeps
// the generated frames at full resolution; any other value runs as quality.
private const val MODE_KEY = "VIRTUAL_FRAMEGEN_MODE"

// Hardware motion search (FrameGen setHardwareMotion): "true" or absent.
private const val HW_MOTION_KEY = "VIRTUAL_FRAMEGEN_HW_MOTION"

// Force generation (FrameGen setForceGeneration): "true" or absent.
private const val FORCE_KEY = "VIRTUAL_FRAMEGEN_FORCE"

// Guessing the next frame (FrameGen setGuessAhead): "true" or absent.
private const val AHEAD_KEY = "VIRTUAL_FRAMEGEN_AHEAD"

// Resolution of the generated frames (FrameGen setGeneratedScale): percent
// of the window, absent = 100.
private const val SCALE_KEY = "VIRTUAL_FRAMEGEN_SCALE"
private const val SCALE_MIN = 50
private const val SCALE_STEP = 10

private val MODES = listOf(
    "quality" to R.string.frame_generation_mode_quality,
    "gamefirst" to R.string.frame_generation_mode_game_first,
)

internal fun capRate(saved: String?): FrameRate = when {
    saved.equals("max", ignoreCase = true) -> FrameRate.Max
    else -> saved?.toIntOrNull()?.takeIf { it > 0 }?.let { FrameRate.Fixed(it.coerceIn(CAP_MIN, MAX_FRAME_RATE)) } ?: FrameRate.Default
}

internal fun capValue(rate: FrameRate): String = when (rate) {
    FrameRate.Default -> "0"
    FrameRate.Max -> "max"
    is FrameRate.Fixed -> rate.fps.toString()
}

/** The max generated fps slider, here and on the frame generation test. */
@Composable
internal fun frameGenCapSlider(saved: String?, enabled: Boolean = true, onChange: (String) -> Unit) {
    frameRateSlider(
        title = stringResource(R.string.frame_generation_max_fps),
        rate = capRate(saved),
        unit = R.string.unit_fps,
        maxLabel = R.string.frame_generation_max_fps_unlimited,
        minFps = CAP_MIN,
        defaultLabel = R.string.frame_generation_max_fps_default,
        enabled = enabled,
    ) { onChange(capValue(it)) }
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
        frameGenerationToggle(
            key = AHEAD_KEY,
            saved = values[AHEAD_KEY],
            title = R.string.frame_generation_ahead,
            note = R.string.frame_generation_ahead_note,
            enabled = enabled,
            onSettingChange = onSettingChange,
        )
        // Shown while dragging; saved when the finger lifts.
        var sliderLevel by remember(values[levelKey]) { mutableFloatStateOf(configuredLevel.toFloat()) }
        Row(Modifier.fillMaxWidth().padding(top = 8.dp), verticalAlignment = Alignment.CenterVertically) {
            Text(
                stringResource(R.string.frame_generation_level),
                style = MaterialTheme.typography.titleMedium,
                modifier = Modifier.weight(1f),
            )
            Text(stringResource(R.string.frame_multiplier, sliderLevel.roundToInt()), style = MaterialTheme.typography.titleMedium)
        }
        Slider(
            value = sliderLevel,
            onValueChange = { sliderLevel = it.roundToInt().toFloat() },
            onValueChangeFinished = { onSettingChange(levelKey, sliderLevel.roundToInt().toString()) },
            valueRange = 1f..VIRTUAL_MAX_LEVEL.toFloat(),
            steps = VIRTUAL_MAX_LEVEL - 2,
            enabled = enabled,
        )
        frameGenCapSlider(values[CAP_KEY], enabled) { onSettingChange(CAP_KEY, it) }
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
            Text(stringResource(R.string.unit_percent, scale), style = MaterialTheme.typography.titleMedium)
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
    choiceRow(
        title = stringResource(R.string.frame_generation_mode),
        options = MODES.map { it.first },
        selected = MODES.firstOrNull { it.first == saved }?.first ?: MODES.first().first,
        enabled = enabled,
        labels = MODES.map { stringResource(it.second) },
        note = stringResource(R.string.frame_generation_mode_note),
    ) { onSettingChange(MODE_KEY, it) }
}
