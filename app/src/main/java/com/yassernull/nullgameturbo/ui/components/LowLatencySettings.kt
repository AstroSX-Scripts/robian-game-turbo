package com.yassernull.nullgameturbo.ui.components

import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import com.yassernull.nullgameturbo.R

private const val LOW_LATENCY_KEY = "VIRTUAL_LOW_LATENCY"

/** Holds the game until the GPU is nearly free, so it reads its input later. Applies live. */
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
