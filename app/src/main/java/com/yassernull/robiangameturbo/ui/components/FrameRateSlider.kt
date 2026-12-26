// One slider for every frame rate and refresh rate setting: Default, a number up to 244, then Max
package com.yassernull.robiangameturbo.ui.components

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
 * A frame rate or refresh rate setting on one slider: its first step is
 * Default (labeled [defaultLabel], such as Default (120)), then the numbers
 * from [minFps] to [MAX_FRAME_RATE], and its last step past them is Max
 * (labeled [maxLabel], such as Unlimited). [unit] shows a number, as
 * "%1$d Hz" or "%1$d fps".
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
    val defaultPosition = minFps - 1
    val maxPosition = MAX_FRAME_RATE + 1
    fun rateAt(position: Int): FrameRate = when {
        position <= defaultPosition -> FrameRate.Default
        position >= maxPosition -> FrameRate.Max
        else -> FrameRate.Fixed(position)
    }
    var position by remember(rate) {
        mutableFloatStateOf(
            when (rate) {
                FrameRate.Default -> defaultPosition
                FrameRate.Max -> maxPosition
                is FrameRate.Fixed -> rate.fps.coerceIn(minFps, MAX_FRAME_RATE)
            }.toFloat(),
        )
    }
    Column(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(title, style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
            Text(
                when (val now = rateAt(position.roundToInt())) {
                    FrameRate.Default -> stringResource(defaultLabel)
                    FrameRate.Max -> stringResource(maxLabel)
                    is FrameRate.Fixed -> stringResource(unit, now.fps)
                },
                style = MaterialTheme.typography.titleMedium,
                color = MaterialTheme.colorScheme.primary,
            )
        }
        Slider(
            value = position,
            onValueChange = { position = it.roundToInt().coerceIn(defaultPosition, maxPosition).toFloat() },
            onValueChangeFinished = { onChange(rateAt(position.roundToInt())) },
            valueRange = defaultPosition.toFloat()..maxPosition.toFloat(),
            enabled = enabled,
        )
    }
}
