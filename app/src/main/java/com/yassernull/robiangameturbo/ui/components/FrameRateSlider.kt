// One slider for every frame rate and refresh rate setting: Default, Max or a number up to 244
package com.yassernull.robiangameturbo.ui.components

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.FilterChip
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
import kotlin.math.roundToInt

/** The highest number any frame rate or refresh rate slider goes to. */
internal const val MAX_FRAME_RATE = 244

/** A frame rate setting: left to the game or the system, at its highest, or a number. */
internal sealed interface FrameRate {
    data object Default : FrameRate

    data object Max : FrameRate

    data class Fixed(val fps: Int) : FrameRate
}

/**
 * A frame rate or refresh rate setting: Default and Max (labeled [maxLabel],
 * such as Unlimited) as two buttons, Default chosen when nothing is saved, and
 * a slider for a number from [minFps] to [MAX_FRAME_RATE]. [defaultLabel] can
 * say what Default means, such as Default (120). Moving the slider
 * chooses its number; a button puts the slider back at its end. [unit] shows a
 * number, as "%1$d Hz" or "%1$d fps".
 */
@Composable
internal fun frameRateSlider(
    title: String,
    rate: FrameRate,
    unit: Int,
    maxLabel: Int,
    minFps: Int = 1,
    defaultLabel: Int = R.string.frame_rate_default,
    enabled: Boolean = true,
    onChange: (FrameRate) -> Unit,
) {
    var shown by remember(rate) { mutableStateOf(rate) }
    var position by remember(rate) {
        mutableFloatStateOf(
            when (rate) {
                FrameRate.Default -> minFps
                FrameRate.Max -> MAX_FRAME_RATE
                is FrameRate.Fixed -> rate.fps.coerceIn(minFps, MAX_FRAME_RATE)
            }.toFloat(),
        )
    }
    fun choose(next: FrameRate) {
        shown = next
        position = when (next) {
            FrameRate.Default -> minFps
            FrameRate.Max -> MAX_FRAME_RATE
            is FrameRate.Fixed -> next.fps
        }.toFloat()
        onChange(next)
    }
    Column(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(title, style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
            Text(
                when (val now = shown) {
                    FrameRate.Default -> stringResource(defaultLabel)
                    FrameRate.Max -> stringResource(maxLabel)
                    is FrameRate.Fixed -> stringResource(unit, now.fps)
                },
                style = MaterialTheme.typography.titleMedium,
                color = MaterialTheme.colorScheme.primary,
            )
        }
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            FilterChip(
                selected = shown == FrameRate.Default,
                onClick = { choose(FrameRate.Default) },
                enabled = enabled,
                label = { Text(stringResource(defaultLabel)) },
            )
            FilterChip(
                selected = shown == FrameRate.Max,
                onClick = { choose(FrameRate.Max) },
                enabled = enabled,
                label = { Text(stringResource(maxLabel)) },
            )
        }
        Slider(
            value = position,
            onValueChange = {
                position = it.roundToInt().coerceIn(minFps, MAX_FRAME_RATE).toFloat()
                shown = FrameRate.Fixed(position.roundToInt())
            },
            onValueChangeFinished = { onChange(FrameRate.Fixed(position.roundToInt())) },
            valueRange = minFps.toFloat()..MAX_FRAME_RATE.toFloat(),
            enabled = enabled,
        )
    }
}
