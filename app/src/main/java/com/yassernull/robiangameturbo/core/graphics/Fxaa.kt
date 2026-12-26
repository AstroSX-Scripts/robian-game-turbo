package com.yassernull.robiangameturbo.core.graphics

/**
 * FXAA settings for virtual apps, used when [AntiAliasing] is FXAA.
 *
 * - VIRTUAL_FXAA_STRENGTH: 0..100, how much sub-pixel aliasing is smoothed.
 * - VIRTUAL_FXAA_PRECISION: 0..100, how faint an edge is still smoothed and
 *   how far along it FXAA looks. Higher is smoother and a little slower.
 */
object Fxaa {
    const val STRENGTH_KEY = "VIRTUAL_FXAA_STRENGTH"
    const val PRECISION_KEY = "VIRTUAL_FXAA_PRECISION"

    const val DEFAULT_STRENGTH = 75
    const val DEFAULT_PRECISION = 50

    fun strength(value: String?): Int = percent(value, DEFAULT_STRENGTH)

    fun precision(value: String?): Int = percent(value, DEFAULT_PRECISION)

    private fun percent(value: String?, default: Int): Int {
        val number = value?.trim()?.toFloatOrNull()?.takeIf { it.isFinite() } ?: return default
        return number.coerceIn(0f, 100f).toInt()
    }
}
