package com.yassernull.robiangameturbo.ui.components

import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import com.yassernull.robiangameturbo.R

private const val LOW_LATENCY_KEY = "VIRTUAL_LOW_LATENCY"

/**
 * Holds the game until the GPU is nearly free, so it reads its input later, and has touches passed on as they come.
 * Applies live, except the latter in a game that reads an input queue: once its window gets the focus again.
 */
@Composable
internal fun lowLatencySwitch(
    values: Map<String, String>,
    enabled: Boolean = true,
    onSettingChange: (String, String) -> Unit,
) {
    switchRow(
        title = stringResource(R.string.low_latency_title),
        checked = values[LOW_LATENCY_KEY].toBoolean(),
        enabled = enabled,
        note = stringResource(R.string.low_latency_note),
    ) { onSettingChange(LOW_LATENCY_KEY, it.toString()) }
}
