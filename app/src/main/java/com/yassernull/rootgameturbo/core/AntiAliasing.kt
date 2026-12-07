package com.yassernull.rootgameturbo.core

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

    fun description(mode: String): String = when (mode) {
        FXAA -> "Fast. Smooths every edge it finds, so the image gets a little softer."
        SMAA -> "Sharper than FXAA: finds the shape of each edge and smooths only that. Costs a little more."
        else -> "No anti-aliasing after the game draws."
    }

    fun smaaQualityDescription(quality: String): String = when (smaaQuality(quality)) {
        LOW -> "Strong edges only, short search. Cheapest."
        MEDIUM -> "More edges, longer search."
        ULTRA -> "Faint edges too, longest search, diagonal and corner handling. Most expensive."
        else -> "Diagonal edges and corners handled. Recommended."
    }
}
