package com.yassernull.robiangameturbo.ui.components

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
import com.yassernull.robiangameturbo.R
import kotlin.math.roundToInt

data class ColorCorrectionValues(
    val red: Int = 255,
    val green: Int = 255,
    val blue: Int = 255,
    val saturation: Int = 100,
)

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
        settingNote(
            stringResource(R.string.virtual_color_adjustment_summary),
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
        colorSlider(stringResource(R.string.settings_color_saturation), values.saturation, 200, percent = true) {
            onValuesChanged(values.copy(saturation = it))
        }
    }
}

@Composable
private fun colorSlider(
    label: String,
    value: Int,
    maximum: Int,
    percent: Boolean = false,
    onValueChange: (Int) -> Unit,
) {
    Column(Modifier.fillMaxWidth().padding(top = 4.dp)) {
        Text(stringResource(R.string.label_value, label, if (percent) stringResource(R.string.unit_percent, value) else value.toString()), style = MaterialTheme.typography.labelLarge)
        Slider(
            value = value.toFloat(),
            onValueChange = { onValueChange(it.roundToInt().coerceIn(0, maximum)) },
            valueRange = 0f..maximum.toFloat(),
            steps = maximum - 1,
        )
    }
}
