// The RAM a game is told the phone has, in the app and in the in-game menu
package com.yassernull.robiangameturbo.ui.components

import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import com.yassernull.robiangameturbo.R

// Read by engine/device as the game starts, in GiB; 0 or absent keeps the phone's own.
internal const val RAM_TOTAL_KEY = "ram>total"
internal const val RAM_FREE_KEY = "ram>free"

@Composable
internal fun ramSettings(values: Map<String, String>, enabled: Boolean = true, onSettingChange: (String, String) -> Unit) {
    ramSlider(
        title = stringResource(R.string.ram_total),
        summary = stringResource(R.string.ram_total_summary),
        zero = stringResource(R.string.ram_device),
        sizes = 2..96,
        stored = values[RAM_TOTAL_KEY],
        enabled = enabled,
    ) { onSettingChange(RAM_TOTAL_KEY, it) }
    ramSlider(
        title = stringResource(R.string.ram_free),
        summary = stringResource(R.string.ram_free_summary),
        zero = stringResource(R.string.ram_automatic),
        sizes = 1..96,
        stored = values[RAM_FREE_KEY],
        enabled = enabled,
    ) { onSettingChange(RAM_FREE_KEY, it) }
}

@Composable
private fun ramSlider(
    title: String,
    summary: String,
    zero: String,
    sizes: IntRange,
    stored: String?,
    enabled: Boolean,
    onChange: (String) -> Unit,
) {
    val stops = listOf(0) + sizes
    val labels = listOf(zero) + sizes.map { stringResource(R.string.unit_gb, it) }
    stepSlider(
        title = title,
        description = summary,
        options = labels,
        selectedIndex = stops.indexOf(stored?.toIntOrNull()).coerceAtLeast(0),
        enabled = enabled,
    ) { onChange(stops[labels.indexOf(it)].toString()) }
}
