package com.yassernull.robiangameturbo.ui.components

import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.setValue
import androidx.compose.ui.res.stringResource
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.graphics.Upscaler

/**
 * Upscaler choice for a virtual app. It has an effect only below 100%
 * resolution. OpenGL ES games pick up a new value within a frame or two;
 * Vulkan games when they next recreate their swapchain (they are asked to).
 */
@Composable
fun upscalerSettings(
    storedValue: String,
    resolutionReduced: Boolean,
    enabled: Boolean = true,
    onValueChange: (String) -> Unit,
) {
    val selected = storedValue.takeIf { it in Upscaler.options } ?: Upscaler.OFF
    choiceRow(
        title = stringResource(R.string.upscaler_title),
        options = Upscaler.options,
        selected = selected,
        enabled = enabled,
        labels = listOf("Off", "SGSR", "SGSR HQ", "Nearest"),
        note = stringResource(Upscaler.descriptionRes(selected)) + when {
            selected == Upscaler.OFF -> ""
            !resolutionReduced -> stringResource(R.string.upscaler_needs_lower_resolution)
            else -> stringResource(R.string.upscaler_supported_games)
        },
        onSelect = onValueChange,
    )
}
