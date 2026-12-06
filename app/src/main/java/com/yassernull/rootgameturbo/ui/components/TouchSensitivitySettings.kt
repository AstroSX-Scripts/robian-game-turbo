package com.yassernull.rootgameturbo.ui.components

import androidx.compose.foundation.layout.Column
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
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.rootgameturbo.R
import java.util.Locale
import kotlin.math.roundToInt

private const val TOUCH_SENSITIVITY_KEY = "VIRTUAL_TOUCH_SENSITIVITY"

@Composable
fun touchSensitivitySettings(
    values: Map<String, String>,
    enabled: Boolean = true,
    onSettingChange: (String, String) -> Unit,
) {
    val configured = values[TOUCH_SENSITIVITY_KEY]?.toFloatOrNull()?.coerceIn(-5f, 10f) ?: 0f
    var sensitivity by remember(values[TOUCH_SENSITIVITY_KEY]) { mutableFloatStateOf(configured) }

    Column(Modifier.fillMaxWidth().padding(top = 8.dp)) {
        Text(stringResource(R.string.touch_sensitivity_title), style = MaterialTheme.typography.titleMedium)
        Text(
            stringResource(R.string.touch_sensitivity_value, sensitivity.roundToInt()),
            style = MaterialTheme.typography.labelLarge,
            modifier = Modifier.padding(top = 4.dp),
        )
        Slider(
            value = sensitivity,
            onValueChange = { sensitivity = it.roundToInt().toFloat().coerceIn(-5f, 10f) },
            onValueChangeFinished = {
                onSettingChange(TOUCH_SENSITIVITY_KEY, String.format(Locale.ROOT, "%d", sensitivity.roundToInt()))
            },
            valueRange = -5f..10f,
            steps = 14,
            enabled = enabled,
        )
        Text(
            stringResource(R.string.touch_sensitivity_note),
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}
