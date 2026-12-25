package com.yassernull.robiangameturbo.graphics

import com.yassernull.robiangameturbo.R

/**
 * Post-process anti-aliasing for virtual apps, applied live at each frame.
 *
 * - VIRTUAL_ANTI_ALIASING: Off, FXAA or SMAA. Before it existed,
 *   VIRTUAL_FXAA=true meant FXAA; that is still read when it is absent.
 * - VIRTUAL_SMAA_QUALITY: Low, Medium, High (default) or Ultra, SMAA's presets.
 * - FXAA's strength and precision: see [Fxaa].
 */
object AntiAliasing {
    const val KEY = "VIRTUAL_ANTI_ALIASING"
    const val LEGACY_FXAA_KEY = "VIRTUAL_FXAA"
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
        if (stored != null) return options.firstOrNull { it == stored } ?: OFF
        return if (values[LEGACY_FXAA_KEY]?.trim() == "true") FXAA else OFF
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
