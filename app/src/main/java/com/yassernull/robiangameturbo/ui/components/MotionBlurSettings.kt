package com.yassernull.robiangameturbo.ui.components

import androidx.compose.animation.AnimatedVisibility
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
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import java.util.Locale
import kotlin.math.roundToInt

@Composable
fun motionBlurSettings(
    values: Map<String, String>,
    enabled: Boolean = true,
    showRestartHint: Boolean = false,
    onSettingChange: (String, String) -> Unit,
) {
    val context = LocalContext.current
    var isEnabled by remember(values["VIRTUAL_MOTION_BLUR"]) {
        mutableStateOf(values["VIRTUAL_MOTION_BLUR"].toBoolean())
    }
    Column(Modifier.fillMaxWidth()) {
        Row(
            Modifier.fillMaxWidth().padding(vertical = 8.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(
                stringResource(R.string.virtual_motion_blur),
                style = MaterialTheme.typography.titleMedium,
                modifier = Modifier.weight(1f),
            )
            Switch(
                checked = isEnabled,
                enabled = enabled,
                onCheckedChange = {
                    isEnabled = it
                    onSettingChange("VIRTUAL_MOTION_BLUR", it.toString())
                },
            )
        }
        AnimatedVisibility(visible = isEnabled) {
            Column(Modifier.fillMaxWidth()) {
                motionBlurSlider(
                    label = stringResource(R.string.motion_blur_strength),
                    storedValue = values["VIRTUAL_MOTION_BLUR_STRENGTH"] ?: "4",
                    defaultValue = 4f,
                    valueRange = 0f..8f,
                    valueText = { String.format(Locale.ROOT, "%.1f", it) },
                    serializedValue = { String.format(Locale.ROOT, "%.1f", it) },
                    onValueChange = { onSettingChange("VIRTUAL_MOTION_BLUR_STRENGTH", it) },
                )
                motionBlurSlider(
                    label = stringResource(R.string.motion_blur_exposure),
                    storedValue = values["VIRTUAL_MOTION_BLUR_EXPOSURE_MS"] ?: "16.667",
                    defaultValue = 16.667f,
                    valueRange = 1f..50f,
                    valueText = { context.getString(R.string.unit_ms, String.format(Locale.ROOT, "%.1f", it)) },
                    serializedValue = { String.format(Locale.ROOT, "%.2f", it) },
                    onValueChange = { onSettingChange("VIRTUAL_MOTION_BLUR_EXPOSURE_MS", it) },
                )
                motionBlurSlider(
                    label = stringResource(R.string.motion_blur_quality),
                    storedValue = values["VIRTUAL_MOTION_BLUR_HISTORY_SCALE"] ?: "1",
                    defaultValue = 1f,
                    valueRange = 1f..4f,
                    steps = 2,
                    valueText = { it.roundToInt().toString() },
                    serializedValue = { it.roundToInt().toString() },
                    onValueChange = { onSettingChange("VIRTUAL_MOTION_BLUR_HISTORY_SCALE", it) },
                )
                settingNote(
                    stringResource(R.string.motion_blur_quality_hint),
                    modifier = Modifier.padding(bottom = 6.dp),
                )
                motionBlurSlider(
                    label = stringResource(R.string.motion_blur_timeout),
                    storedValue = values["VIRTUAL_MOTION_BLUR_TIMEOUT_MS"] ?: "150",
                    defaultValue = 150f,
                    valueRange = 16f..250f,
                    valueText = { context.getString(R.string.unit_ms, it.roundToInt().toString()) },
                    serializedValue = { it.roundToInt().toString() },
                    onValueChange = { onSettingChange("VIRTUAL_MOTION_BLUR_TIMEOUT_MS", it) },
                )
                motionBlurSlider(
                    label = stringResource(R.string.motion_blur_memory),
                    storedValue = values["VIRTUAL_MOTION_BLUR_MEMORY_MB"] ?: "128",
                    defaultValue = 128f,
                    valueRange = 8f..128f,
                    valueText = { context.getString(R.string.unit_mb, it.roundToInt()) },
                    serializedValue = { it.roundToInt().toString() },
                    onValueChange = { onSettingChange("VIRTUAL_MOTION_BLUR_MEMORY_MB", it) },
                )
                motionBlurToggle(
                    label = stringResource(R.string.motion_blur_debug),
                    checked = values["VIRTUAL_MOTION_BLUR_DEBUG"].toBoolean(),
                    onCheckedChange = { onSettingChange("VIRTUAL_MOTION_BLUR_DEBUG", it.toString()) },
                )
                if (showRestartHint) {
                    settingNote(
                        stringResource(R.string.motion_blur_restart_hint),
                        modifier = Modifier.padding(top = 6.dp),
                    )
                }
            }
        }
    }
}

/** Shown in Logs. It has nothing to record while motion blur is off. */
@Composable
internal fun blurLogSwitch(values: Map<String, String>, enabled: Boolean = true, onSettingChange: (String, String) -> Unit) {
    switchRow(
        stringResource(R.string.blur_log),
        values["VIRTUAL_BLUR_LOG"].toBoolean(),
        enabled = enabled && values["VIRTUAL_MOTION_BLUR"].toBoolean(),
    ) { onSettingChange("VIRTUAL_BLUR_LOG", it.toString()) }
}

@Composable
private fun motionBlurSlider(
    label: String,
    storedValue: String,
    defaultValue: Float,
    valueRange: ClosedFloatingPointRange<Float>,
    steps: Int = 0,
    valueText: (Float) -> String,
    serializedValue: (Float) -> String,
    onValueChange: (String) -> Unit,
) {
    var value by remember(storedValue) {
        mutableFloatStateOf((storedValue.toFloatOrNull() ?: defaultValue).coerceIn(valueRange))
    }
    Column(Modifier.fillMaxWidth().padding(top = 6.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(label, style = MaterialTheme.typography.bodyMedium, modifier = Modifier.weight(1f))
            Text(valueText(value), style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.primary)
        }
        Slider(
            value = value,
            onValueChange = { value = it },
            onValueChangeFinished = { onValueChange(serializedValue(value)) },
            valueRange = valueRange,
            steps = steps,
        )
    }
}

@Composable
private fun motionBlurToggle(
    label: String,
    checked: Boolean,
    onCheckedChange: (Boolean) -> Unit,
) {
    var currentChecked by remember(checked) { mutableStateOf(checked) }
    Row(
        Modifier.fillMaxWidth().padding(vertical = 4.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(label, style = MaterialTheme.typography.bodyMedium, modifier = Modifier.weight(1f))
        Switch(
            checked = currentChecked,
            onCheckedChange = {
                currentChecked = it
                onCheckedChange(it)
            },
        )
    }
}
