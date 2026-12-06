package com.yassernull.rootgameturbo.ui.components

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
import androidx.compose.ui.unit.dp
import com.yassernull.rootgameturbo.core.Fxaa
import kotlin.math.roundToInt

/** FXAA on/off with its strength and precision; changes apply while the game runs. */
@Composable
fun fxaaSettings(
    values: Map<String, String>,
    enabled: Boolean = true,
    onSettingChange: (String, String) -> Unit,
) {
    var isEnabled by remember(values[Fxaa.KEY]) { mutableStateOf(Fxaa.enabled(values[Fxaa.KEY])) }
    Column(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Text("FXAA", style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
            Switch(
                checked = isEnabled,
                enabled = enabled,
                onCheckedChange = {
                    isEnabled = it
                    onSettingChange(Fxaa.KEY, it.toString())
                },
            )
        }
        Text(
            "Smooths jagged edges after the game draws. Cheaper than MSAA, slightly softer image." +
                " Runs before the upscaler when upscaling is on.",
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        AnimatedVisibility(visible = isEnabled) {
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
