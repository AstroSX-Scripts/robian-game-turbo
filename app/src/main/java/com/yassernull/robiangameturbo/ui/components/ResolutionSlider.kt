package com.yassernull.robiangameturbo.ui.components

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Edit
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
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
import kotlin.math.abs
import kotlin.math.roundToInt

private const val MIN_PERCENT = 25
private const val MAX_PERCENT = 100
private const val PERCENT_STEP = 5

/** A stored SCREEN_RESOLUTION value relative to the display's native size. */
internal data class RenderScale(val width: Int, val height: Int, val percent: Int, val custom: Boolean)

private val SIZE = Regex("""\s*(\d+)\s*[xX]\s*(\d+)\s*""")

/** Size for [percent] of the native size, the same rounding as the old presets. */
internal fun scaledResolution(nativeWidth: Int, nativeHeight: Int, percent: Int): Pair<Int, Int> = (nativeWidth * percent / 100.0).toInt().coerceAtLeast(1) to (nativeHeight * percent / 100.0).toInt().coerceAtLeast(1)

/** Null for Default or an unparseable value. Custom means a different aspect ratio. */
internal fun parseRenderScale(value: String, nativeWidth: Int, nativeHeight: Int): RenderScale? {
    val match = SIZE.matchEntire(value) ?: return null
    val width = match.groupValues[1].toIntOrNull()?.takeIf { it > 0 } ?: return null
    val height = match.groupValues[2].toIntOrNull()?.takeIf { it > 0 } ?: return null
    if (nativeWidth <= 0 || nativeHeight <= 0) return RenderScale(width, height, MAX_PERCENT, custom = true)
    // Stored sizes can follow either orientation; compare long and short sides.
    val longRatio = maxOf(width, height).toDouble() / maxOf(nativeWidth, nativeHeight)
    val shortRatio = minOf(width, height).toDouble() / minOf(nativeWidth, nativeHeight)
    val percent = (longRatio * 100).roundToInt()
    return RenderScale(width, height, percent, custom = abs(longRatio - shortRatio) > 0.01)
}

/** True when a stored SCREEN_RESOLUTION renders below the display size. */
fun resolutionReduced(value: String, nativeWidth: Int, nativeHeight: Int): Boolean {
    val scale = parseRenderScale(value, nativeWidth, nativeHeight) ?: return false
    return scale.custom || scale.percent < MAX_PERCENT
}

/**
 * Render resolution as a percentage of the display. 100% stores Default; any
 * other position stores the matching "WxH" SCREEN_RESOLUTION value.
 */
@Composable
fun resolutionSlider(
    storedValue: String,
    nativeWidth: Int,
    nativeHeight: Int,
    enabled: Boolean = true,
    onCustomClick: (() -> Unit)? = null,
    onValueChange: (String) -> Unit,
) {
    val known = nativeWidth > 0 && nativeHeight > 0
    val stored = remember(storedValue, nativeWidth, nativeHeight) { parseRenderScale(storedValue, nativeWidth, nativeHeight) }
    val storedPercent = stored?.percent ?: MAX_PERCENT
    var percent by remember(storedValue, nativeWidth, nativeHeight) {
        mutableFloatStateOf(storedPercent.coerceIn(MIN_PERCENT, MAX_PERCENT).toFloat())
    }
    // Until the slider is moved, describe the stored value exactly.
    val moved = percent.roundToInt() != storedPercent.coerceIn(MIN_PERCENT, MAX_PERCENT)
    val current = percent.roundToInt()
    val label = when {
        !moved && stored != null && stored.custom -> stringResource(R.string.resolution_custom_size, stored.width, stored.height)
        !moved && stored != null -> stringResource(R.string.resolution_percent_size, stored.percent, stored.width, stored.height)
        current >= MAX_PERCENT -> stringResource(R.string.screen_fps_default)
        known -> scaledResolution(nativeWidth, nativeHeight, current).let { (w, h) -> stringResource(R.string.resolution_percent_size, current, w, h) }
        else -> stringResource(R.string.unit_percent, current)
    }

    Column(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(stringResource(R.string.resolution_title), style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
            Text(label, style = MaterialTheme.typography.titleMedium, color = MaterialTheme.colorScheme.primary)
            if (onCustomClick != null) {
                IconButton(onClick = onCustomClick, enabled = enabled) {
                    Icon(Icons.Default.Edit, contentDescription = stringResource(R.string.resolution_custom))
                }
            }
        }
        Slider(
            value = percent,
            onValueChange = {
                percent = ((it / PERCENT_STEP).roundToInt() * PERCENT_STEP).coerceIn(MIN_PERCENT, MAX_PERCENT).toFloat()
            },
            onValueChangeFinished = {
                val selected = percent.roundToInt()
                onValueChange(
                    if (selected >= MAX_PERCENT) {
                        "Default"
                    } else {
                        scaledResolution(nativeWidth, nativeHeight, selected).let { (w, h) -> "${w}x$h" }
                    },
                )
            },
            valueRange = MIN_PERCENT.toFloat()..MAX_PERCENT.toFloat(),
            steps = (MAX_PERCENT - MIN_PERCENT) / PERCENT_STEP - 1,
            enabled = enabled && known,
        )
        Row {
            Text(stringResource(R.string.unit_percent, MIN_PERCENT), style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant, modifier = Modifier.weight(1f))
            Text(stringResource(R.string.dot_pair, stringResource(R.string.unit_percent, MAX_PERCENT), stringResource(R.string.screen_fps_default)), style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
        }
        if (!known) {
            Text(
                stringResource(R.string.resolution_unknown_display),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
    }
}
