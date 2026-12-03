package com.yassernull.rootgameturbo.ui.components

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.unit.dp
import com.yassernull.rootgameturbo.R
import com.yassernull.rootgameturbo.core.Preferences
import kotlin.math.roundToInt

data class ColorCorrectionValues(
    val red: Int = 255,
    val green: Int = 255,
    val blue: Int = 255,
    val saturation: Int = 100,
)

@Composable
fun colorCorrectionSettings(
    settings: Preferences.Settings,
    onValuesChanged: (red: Int, green: Int, blue: Int, saturation: Int) -> Unit,
) {
    Column(Modifier.fillMaxWidth()) {
        Text(
            stringResource(R.string.settings_section_colors),
            style = MaterialTheme.typography.titleMedium,
            modifier = Modifier.padding(vertical = 8.dp),
        )
        Text(
            stringResource(R.string.settings_color_adjustment_summary),
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(bottom = 4.dp),
        )
        colorSlider(stringResource(R.string.settings_color_red), settings.colorRed, 255) {
            onValuesChanged(it, settings.colorGreen, settings.colorBlue, settings.colorSaturation)
        }
        colorSlider(stringResource(R.string.settings_color_green), settings.colorGreen, 255) {
            onValuesChanged(settings.colorRed, it, settings.colorBlue, settings.colorSaturation)
        }
        colorSlider(stringResource(R.string.settings_color_blue), settings.colorBlue, 255) {
            onValuesChanged(settings.colorRed, settings.colorGreen, it, settings.colorSaturation)
        }
        colorSlider(stringResource(R.string.settings_color_saturation), settings.colorSaturation, 200, "%") {
            onValuesChanged(settings.colorRed, settings.colorGreen, settings.colorBlue, it)
        }
    }
}

@Composable
fun gameColorCorrectionSettings(
    values: ColorCorrectionValues,
    onValuesChanged: (ColorCorrectionValues) -> Unit,
) {
    Column(Modifier.fillMaxWidth()) {
        Text(
            stringResource(R.string.settings_section_colors),
            style = MaterialTheme.typography.titleMedium,
            modifier = Modifier.padding(vertical = 8.dp),
        )
        Text(
            stringResource(R.string.virtual_color_adjustment_summary),
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
            modifier = Modifier.padding(bottom = 4.dp),
        )
        colorSlider(stringResource(R.string.settings_color_red), values.red, 255) {
            onValuesChanged(values.copy(red = it))
        }
        colorSlider(stringResource(R.string.settings_color_green), values.green, 255) {
            onValuesChanged(values.copy(green = it))
        }
        colorSlider(stringResource(R.string.settings_color_blue), values.blue, 255) {
            onValuesChanged(values.copy(blue = it))
        }
        colorSlider(stringResource(R.string.settings_color_saturation), values.saturation, 200, "%") {
            onValuesChanged(values.copy(saturation = it))
        }
    }
}

@Composable
private fun colorSlider(
    label: String,
    value: Int,
    maximum: Int,
    valueSuffix: String = "",
    onValueChange: (Int) -> Unit,
) {
    Column(Modifier.fillMaxWidth().padding(top = 4.dp)) {
        Text("$label: $value$valueSuffix", style = MaterialTheme.typography.labelLarge)
        Slider(
            value = value.toFloat(),
            onValueChange = { onValueChange(it.roundToInt().coerceIn(0, maximum)) },
            valueRange = 0f..maximum.toFloat(),
            steps = maximum - 1,
        )
    }
}
