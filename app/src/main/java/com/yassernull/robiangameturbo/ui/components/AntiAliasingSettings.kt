package com.yassernull.robiangameturbo.ui.components

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.MaterialTheme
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
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.graphics.AntiAliasing
import com.yassernull.robiangameturbo.core.graphics.Fxaa
import kotlin.math.roundToInt

/**
 * Post-process anti-aliasing: Off, FXAA or SMAA, and the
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
    Column(Modifier.fillMaxWidth()) {
        choiceRow(
            title = stringResource(R.string.anti_aliasing_title),
            options = AntiAliasing.options,
            selected = mode,
            enabled = enabled,
            note = stringResource(AntiAliasing.descriptionRes(mode)) +
                if (mode != AntiAliasing.OFF) stringResource(R.string.anti_aliasing_before_upscaler) else "",
        ) {
            mode = it
            onSettingChange(AntiAliasing.KEY, it)
        }
        AnimatedVisibility(visible = mode == AntiAliasing.FXAA) {
            Column(Modifier.fillMaxWidth()) {
                percentSlider(
                    label = stringResource(R.string.anti_aliasing_strength),
                    description = stringResource(R.string.anti_aliasing_strength_note),
                    storedValue = Fxaa.strength(values[Fxaa.STRENGTH_KEY]),
                    enabled = enabled,
                ) { onSettingChange(Fxaa.STRENGTH_KEY, it.toString()) }
                percentSlider(
                    label = stringResource(R.string.anti_aliasing_precision),
                    description = stringResource(R.string.anti_aliasing_precision_note),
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
    val quality = AntiAliasing.smaaQuality(storedValue)
    choiceRow(
        title = stringResource(R.string.anti_aliasing_quality),
        options = AntiAliasing.smaaQualities,
        selected = quality,
        enabled = enabled,
        note = stringResource(AntiAliasing.smaaQualityDescriptionRes(quality)),
        onSelect = onValueChange,
    )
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
            Text(stringResource(R.string.unit_percent, value.roundToInt()), style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.primary)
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
        settingNote(description)
    }
}
