package com.yassernull.robiangameturbo.ui.components

import android.content.Context
import android.hardware.display.DisplayManager
import android.view.Display
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.res.stringResource
import com.yassernull.robiangameturbo.R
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
    val rate = when {
        storedValue.equals("Max", ignoreCase = true) -> FrameRate.Max
        storedValue.equals("Default", ignoreCase = true) || storedValue.isBlank() -> FrameRate.Default
        else -> storedValue.toFloatOrNull()?.roundToInt()?.takeIf { it > 0 }?.let { FrameRate.Fixed(it.coerceAtMost(MAX_FRAME_RATE)) } ?: FrameRate.Default
    }
    var unlocked by remember(unlockValue) { mutableStateOf(unlockValue.toBoolean()) }

    Column(Modifier.fillMaxWidth()) {
        frameRateSlider(
            title = stringResource(R.string.refresh_rate_title),
            rate = rate,
            unit = R.string.unit_hz,
            maxLabel = R.string.frame_rate_max,
            enabled = enabled,
        ) { chosen ->
            onValueChange(
                when (chosen) {
                    FrameRate.Default -> "Default"
                    FrameRate.Max -> "Max"
                    is FrameRate.Fixed -> chosen.fps.toString()
                },
            )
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
            settingNote(
                stringResource(R.string.screen_fps_unlock_note),
            )
        }
        if (rate == FrameRate.Max) {
            settingNote(
                stringResource(R.string.screen_fps_max_note),
            )
        }
        physicalMaxHz?.let { maxHz ->
            settingNote(
                stringResource(R.string.screen_fps_physical_max, maxHz),
            )
            if (rate is FrameRate.Fixed && rate.fps > maxHz) {
                settingNote(
                    stringResource(R.string.screen_fps_exceeds_physical, rate.fps, maxHz),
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
    val rate = when {
        storedValue.equals("max", ignoreCase = true) -> FrameRate.Max
        else -> storedValue.toIntOrNull()?.takeIf { it > 0 }?.let { FrameRate.Fixed(it.coerceAtMost(MAX_FRAME_RATE)) } ?: FrameRate.Default
    }
    Column(Modifier.fillMaxWidth()) {
        frameRateSlider(
            title = stringResource(R.string.game_fps_title),
            rate = rate,
            unit = R.string.unit_fps,
            maxLabel = R.string.frame_rate_unlimited,
            minFps = MIN_GAME_FPS,
            enabled = enabled,
        ) { chosen ->
            onValueChange(
                when (chosen) {
                    FrameRate.Default -> "0"
                    FrameRate.Max -> "max"
                    is FrameRate.Fixed -> chosen.fps.toString()
                },
            )
        }
        settingNote(
            stringResource(R.string.game_fps_note),
        )
        if (onUnlockValueChange != null) {
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                Text(stringResource(R.string.game_fps_unlock), style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
                Switch(
                    checked = unlockValue.toBoolean(),
                    enabled = enabled,
                    onCheckedChange = { onUnlockValueChange(it.toString()) },
                )
            }
        }
    }
}

// The module reads a game frame cap from 10 fps up.
private const val MIN_GAME_FPS = 10
