package com.yassernull.rootgameturbo.ui.components

import android.content.Context
import android.hardware.display.DisplayManager
import android.view.Display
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
import com.yassernull.rootgameturbo.R
import kotlin.math.roundToInt

@Composable
fun screenFpsSlider(
    storedValue: String,
    enabled: Boolean = true,
    unlockValue: String? = null,
    onUnlockValueChange: ((String) -> Unit)? = null,
    onValueChange: (String) -> Unit,
) {
    val context = LocalContext.current
    val physicalMaxHz = remember(context) {
        (context.getSystemService(Context.DISPLAY_SERVICE) as? DisplayManager)
            ?.getDisplay(Display.DEFAULT_DISPLAY)
            ?.supportedModes
            ?.maxOfOrNull { it.refreshRate }
            ?.roundToInt()
    }
    val storedFps = when {
        storedValue.equals("Max", ignoreCase = true) -> MAX_POSITION
        storedValue.equals("Default", ignoreCase = true) || storedValue.isBlank() -> DEFAULT_POSITION
        else -> storedValue.toFloatOrNull()?.roundToInt()?.coerceIn(DEFAULT_POSITION, MAX_POSITION) ?: DEFAULT_POSITION
    }
    var fps by remember(storedValue) { mutableFloatStateOf(storedFps.toFloat()) }
    var unlocked by remember(unlockValue) { mutableStateOf(unlockValue.toBoolean()) }

    Column(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text("Refresh Rate", style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
            Text(
                when (fps.roundToInt()) {
                    DEFAULT_POSITION -> stringResource(R.string.screen_fps_default)
                    MAX_POSITION -> stringResource(R.string.screen_fps_max)
                    else -> "${fps.roundToInt()} Hz"
                },
                style = MaterialTheme.typography.titleMedium,
                color = MaterialTheme.colorScheme.primary,
            )
        }
        Slider(
            value = fps,
            onValueChange = {
                fps = it.roundToInt().coerceIn(DEFAULT_POSITION, MAX_POSITION).toFloat()
            },
            onValueChangeFinished = {
                onValueChange(
                    when (fps.roundToInt()) {
                        DEFAULT_POSITION -> "Default"
                        MAX_POSITION -> "Max"
                        else -> fps.roundToInt().toString()
                    },
                )
            },
            valueRange = DEFAULT_POSITION.toFloat()..MAX_POSITION.toFloat(),
            enabled = enabled,
        )
        Row {
            Text("${stringResource(R.string.screen_fps_default)} · 0", style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.weight(1f))
            Text("240", style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            Text(" · ${stringResource(R.string.screen_fps_max)}", style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        if (onUnlockValueChange != null) {
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                Text(stringResource(R.string.screen_fps_unlock), style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
                Switch(
                    checked = unlocked,
                    enabled = enabled,
                    onCheckedChange = {
                        unlocked = it
                        onUnlockValueChange(it.toString())
                    },
                )
            }
            Text(
                stringResource(R.string.screen_fps_unlock_note),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
        if (fps.roundToInt() == MAX_POSITION) {
            Text(
                stringResource(R.string.screen_fps_max_note),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
        physicalMaxHz?.let { maxHz ->
            Text(
                stringResource(R.string.screen_fps_physical_max, maxHz),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            if (fps.roundToInt() in 1..MAX_FPS && fps.roundToInt() > maxHz) {
                Text(
                    stringResource(R.string.screen_fps_exceeds_physical, fps.roundToInt(), maxHz),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
    }
}

@Composable
fun gameFpsSlider(
    storedValue: String,
    enabled: Boolean = true,
    unlockValue: String? = null,
    onUnlockValueChange: ((String) -> Unit)? = null,
    onValueChange: (String) -> Unit,
) {
    val configured = storedValue.toIntOrNull()?.coerceIn(0, MAX_FPS) ?: 0
    var fps by remember(storedValue) { mutableFloatStateOf(configured.toFloat()) }
    Column(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text("Game Fps", style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
            Text(
                if (fps.roundToInt() == 0) stringResource(R.string.screen_fps_default) else "${fps.roundToInt()} FPS",
                style = MaterialTheme.typography.titleMedium,
                color = MaterialTheme.colorScheme.primary,
            )
        }
        Slider(
            value = fps,
            onValueChange = { fps = it.roundToInt().toFloat() },
            onValueChangeFinished = { onValueChange(fps.roundToInt().toString()) },
            valueRange = 0f..MAX_FPS.toFloat(),
            enabled = enabled,
        )
        Text(
            "Limits the game's original frames. Generated frames can go higher, up to the Screen refresh rate.",
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        if (onUnlockValueChange != null) {
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                Text("Allow unsynchronized game frames", style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
                Switch(
                    checked = unlockValue.toBoolean(),
                    enabled = enabled,
                    onCheckedChange = { onUnlockValueChange(it.toString()) },
                )
            }
        }
    }
}

private const val MAX_FPS = 240
private const val DEFAULT_POSITION = 0
private const val MAX_POSITION = MAX_FPS + 1
