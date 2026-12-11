package com.yassernull.rootgameturbo.ui.components

import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Slider
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import com.yassernull.rootgameturbo.R
import com.yassernull.rootgameturbo.core.Msaa
import com.yassernull.rootgameturbo.core.TextureQuality
import kotlin.math.roundToInt

/**
 * Mipmap LOD bias, texture filtering, MSAA, anti-aliasing and anisotropic filtering for
 * a virtual app. The game reads all but FXAA and SMAA when it sets up its textures, so
 * they apply from its next start; FXAA and SMAA apply live.
 */
@Composable
fun textureQualitySettings(
    values: Map<String, String>,
    enabled: Boolean = true,
    onSettingChange: (String, String) -> Unit,
) {
    stepSlider(
        title = stringResource(R.string.texture_lod_bias),
        description = stringResource(R.string.texture_lod_bias_note),
        options = TextureQuality.lodBiasOptions,
        selectedIndex = TextureQuality.lodBiasIndex(values[TextureQuality.LOD_BIAS_KEY]),
        enabled = enabled,
    ) { onSettingChange(TextureQuality.LOD_BIAS_KEY, it) }

    var filtering by remember(values[TextureQuality.FILTERING_KEY]) {
        mutableStateOf(TextureQuality.filteringOption(values[TextureQuality.FILTERING_KEY]))
    }
    Column(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
        Text(stringResource(R.string.texture_filtering), style = MaterialTheme.typography.titleMedium)
        SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
            TextureQuality.filteringOptions.forEachIndexed { index, option ->
                SegmentedButton(
                    selected = option == filtering,
                    onClick = {
                        if (option != filtering) {
                            filtering = option
                            onSettingChange(TextureQuality.FILTERING_KEY, option)
                        }
                    },
                    shape = SegmentedButtonDefaults.itemShape(index, TextureQuality.filteringOptions.size),
                    enabled = enabled,
                    label = { Text(option, maxLines = 1) },
                )
            }
        }
        Text(
            when (filtering) {
                TextureQuality.PERFORMANCE -> stringResource(R.string.texture_filtering_performance_note)
                TextureQuality.BALANCED -> stringResource(R.string.texture_filtering_balanced_note)
                else -> stringResource(R.string.texture_filtering_default_note)
            },
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }

    var msaa by remember(values[Msaa.KEY]) { mutableStateOf(Msaa.option(values[Msaa.KEY])) }
    Column(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
        Text("MSAA", style = MaterialTheme.typography.titleMedium)
        SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
            Msaa.options.forEachIndexed { index, option ->
                SegmentedButton(
                    selected = option == msaa,
                    onClick = {
                        if (option != msaa) {
                            msaa = option
                            onSettingChange(Msaa.KEY, option)
                        }
                    },
                    shape = SegmentedButtonDefaults.itemShape(index, Msaa.options.size),
                    enabled = enabled,
                    label = { Text(option, maxLines = 1) },
                )
            }
        }
        Text(
            stringResource(Msaa.descriptionRes(msaa)) + when (Msaa.samples(msaa)) {
                0 -> ""
                1 -> stringResource(R.string.msaa_lower_vulkan_note)
                else -> stringResource(R.string.msaa_lower_note)
            },
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }

    antiAliasingSettings(values, enabled, onSettingChange)

    stepSlider(
        title = stringResource(R.string.texture_anisotropy),
        description = stringResource(R.string.texture_anisotropy_note),
        options = TextureQuality.anisotropyOptions,
        selectedIndex = TextureQuality.anisotropyIndex(values[TextureQuality.ANISOTROPY_KEY]),
        enabled = enabled,
    ) { onSettingChange(TextureQuality.ANISOTROPY_KEY, it) }

    Text(
        stringResource(R.string.texture_apply_note),
        style = MaterialTheme.typography.bodySmall,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
    )
}

/** A slider over named stops, with the stops written under it. */
@Composable
private fun stepSlider(
    title: String,
    description: String,
    options: List<String>,
    selectedIndex: Int,
    enabled: Boolean,
    onValueChange: (String) -> Unit,
) {
    var position by remember(selectedIndex) { mutableFloatStateOf(selectedIndex.toFloat()) }
    val last = options.lastIndex
    Column(Modifier.fillMaxWidth().padding(vertical = 6.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(title, style = MaterialTheme.typography.titleMedium, modifier = Modifier.weight(1f))
            Text(
                options[position.roundToInt().coerceIn(0, last)],
                style = MaterialTheme.typography.titleMedium,
                color = MaterialTheme.colorScheme.primary,
            )
        }
        Slider(
            value = position,
            onValueChange = { position = it.roundToInt().coerceIn(0, last).toFloat() },
            onValueChangeFinished = {
                val index = position.roundToInt().coerceIn(0, last)
                if (index != selectedIndex) onValueChange(options[index])
            },
            valueRange = 0f..last.toFloat(),
            steps = last - 1,
            enabled = enabled,
        )
        Row(Modifier.fillMaxWidth()) {
            options.forEachIndexed { index, option ->
                Text(
                    option,
                    style = MaterialTheme.typography.labelSmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                    textAlign = when (index) {
                        0 -> TextAlign.Start
                        last -> TextAlign.End
                        else -> TextAlign.Center
                    },
                    maxLines = 1,
                    modifier = Modifier.weight(1f),
                )
            }
        }
        Text(
            description,
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}
