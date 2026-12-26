package com.yassernull.robiangameturbo.ui.components

import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.setValue
import androidx.compose.ui.res.stringResource
import com.yassernull.robiangameturbo.R
import com.yassernull.robiangameturbo.core.graphics.Msaa
import com.yassernull.robiangameturbo.core.graphics.TextureQuality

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

    val filtering = TextureQuality.filteringOption(values[TextureQuality.FILTERING_KEY])
    choiceRow(
        title = stringResource(R.string.texture_filtering),
        options = TextureQuality.filteringOptions,
        selected = filtering,
        enabled = enabled,
        labels = listOf(
            stringResource(R.string.texture_filtering_performance),
            stringResource(R.string.texture_filtering_balanced),
            stringResource(R.string.texture_filtering_quality),
        ),
        note = stringResource(
            when (filtering) {
                TextureQuality.PERFORMANCE -> R.string.texture_filtering_performance_note
                TextureQuality.BALANCED -> R.string.texture_filtering_balanced_note
                else -> R.string.texture_filtering_default_note
            },
        ),
    ) { onSettingChange(TextureQuality.FILTERING_KEY, it) }

    val msaa = Msaa.option(values[Msaa.KEY])
    stepSlider(
        title = stringResource(R.string.msaa_title),
        description = stringResource(Msaa.descriptionRes(msaa)) + when (Msaa.samples(msaa)) {
            0 -> ""
            1 -> stringResource(R.string.msaa_lower_vulkan_note)
            else -> stringResource(R.string.msaa_lower_note)
        },
        options = Msaa.options,
        selectedIndex = Msaa.options.indexOf(msaa),
        enabled = enabled,
    ) { onSettingChange(Msaa.KEY, it) }

    antiAliasingSettings(values, enabled, onSettingChange)

    stepSlider(
        title = stringResource(R.string.texture_anisotropy),
        description = stringResource(R.string.texture_anisotropy_note),
        options = TextureQuality.anisotropyOptions,
        selectedIndex = TextureQuality.anisotropyIndex(values[TextureQuality.ANISOTROPY_KEY]),
        enabled = enabled,
    ) { onSettingChange(TextureQuality.ANISOTROPY_KEY, it) }

    settingNote(stringResource(R.string.texture_apply_note))
}
