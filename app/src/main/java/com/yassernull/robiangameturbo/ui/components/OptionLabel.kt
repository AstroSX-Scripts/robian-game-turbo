// The shown name of a stored setting value
package com.yassernull.robiangameturbo.ui.components

import androidx.annotation.StringRes
import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import com.yassernull.robiangameturbo.R

/** Words saved in game profiles, and the strings shown for them. Other values are shown as they are. */
@StringRes
private fun optionRes(option: String): Int? = when (option) {
    "Default" -> R.string.option_default
    "Custom" -> R.string.option_custom
    "On" -> R.string.option_on
    "Off" -> R.string.option_off
    "Max" -> R.string.option_max
    "Low" -> R.string.option_low
    "Medium" -> R.string.option_medium
    "High" -> R.string.option_high
    "Ultra" -> R.string.option_ultra
    "Nearest" -> R.string.option_nearest
    "SGSR Quality" -> R.string.option_sgsr_quality
    else -> null
}

@Composable
internal fun optionLabel(option: String): String = optionRes(option)?.let { stringResource(it) } ?: option
