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
import com.yassernull.rootgameturbo.core.FrameBlending
import kotlin.math.roundToInt

/**
 * Frame blending: a switch, and while it is on the shutter. Changes apply
 * while the game runs.
 */
@Composable
fun frameBlendingSettings(
    values: Map<String, String>,
    enabled: Boolean = true,
    onSettingChange: (String, String) -> Unit,
) {
    val stored = FrameBlending.enabled(values[FrameBlending.KEY])
    var checked by remember(stored) { mutableStateOf(stored) }
    Column(Modifier.fillMaxWidth().padding(vertical = 8.dp)) {
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
            Text("Frame Blending", style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
            Switch(
                checked = checked,
                enabled = enabled,
                onCheckedChange = {
                    checked = it
                    onSettingChange(FrameBlending.KEY, it.toString())
                },
            )
        }
        Text(
            "Frames above the Screen FPS are merged into the frame the screen shows, instead of being dropped: " +
                "smoother motion with a natural blur. Leave Game FPS uncapped so there are frames to merge. " +
                "With frame generation it merges the generated frames too; the generation level stays as you set it.",
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        AnimatedVisibility(visible = checked) {
            val storedShutter = FrameBlending.shutter(values[FrameBlending.SHUTTER_KEY])
            var shutter by remember(storedShutter) { mutableFloatStateOf(storedShutter.toFloat()) }
            Column(Modifier.fillMaxWidth().padding(top = 6.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text("Shutter", style = MaterialTheme.typography.bodyMedium, modifier = Modifier.weight(1f))
                    Text("${shutter.roundToInt()}%", style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.primary)
                }
                Slider(
                    value = shutter,
                    onValueChange = { shutter = (it / 5f).roundToInt() * 5f },
                    onValueChangeFinished = {
                        val percent = shutter.roundToInt().coerceIn(FrameBlending.MIN_SHUTTER, 100)
                        if (percent != storedShutter) onSettingChange(FrameBlending.SHUTTER_KEY, percent.toString())
                    },
                    valueRange = FrameBlending.MIN_SHUTTER.toFloat()..100f,
                    enabled = enabled,
                )
                Text(
                    "100% merges every frame of a refresh evenly. Lower favors the newest frames: less trailing, less smoothing.",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
    }
}
