package com.yassernull.robiangameturbo.core.graphics

import com.yassernull.robiangameturbo.R

/**
 * Post-process anti-aliasing for virtual apps, applied live at each frame.
 *
 * - VIRTUAL_ANTI_ALIASING: Off (default), FXAA or SMAA.
 * - VIRTUAL_SMAA_QUALITY: Low, Medium, High (default) or Ultra, SMAA's presets.
 * - FXAA's strength and precision: see [Fxaa].
 */
object AntiAliasing {
    const val KEY = "VIRTUAL_ANTI_ALIASING"
    const val SMAA_QUALITY_KEY = "VIRTUAL_SMAA_QUALITY"

    const val OFF = "Off"
    const val FXAA = "FXAA"
    const val SMAA = "SMAA"
    val options = listOf(OFF, FXAA, SMAA)

    const val LOW = "Low"
    const val MEDIUM = "Medium"
    const val HIGH = "High"
    const val ULTRA = "Ultra"
    val smaaQualities = listOf(LOW, MEDIUM, HIGH, ULTRA)

    /** The mode in [values], an entry of [options]. */
    fun mode(values: Map<String, String>): String {
        val stored = values[KEY]?.trim()
        return options.firstOrNull { it == stored } ?: OFF
    }

    fun smaaQuality(value: String?): String = smaaQualities.firstOrNull { it == value?.trim() } ?: HIGH

    fun descriptionRes(mode: String): Int = when (mode) {
        FXAA -> R.string.anti_aliasing_fxaa_note
        SMAA -> R.string.anti_aliasing_smaa_note
        else -> R.string.anti_aliasing_off_note
    }

    fun smaaQualityDescriptionRes(quality: String): Int = when (smaaQuality(quality)) {
        LOW -> R.string.smaa_low_note
        MEDIUM -> R.string.smaa_medium_note
        ULTRA -> R.string.smaa_ultra_note
        else -> R.string.smaa_high_note
    }
}
