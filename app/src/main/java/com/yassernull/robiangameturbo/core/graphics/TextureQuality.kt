package com.yassernull.robiangameturbo.core.graphics

/**
 * Texture quality for virtual apps, read when the game starts.
 *
 * - VIRTUAL_LOD_BIAS: mipmap LOD bias, Default or -4..4. Positive values pick
 *   smaller mipmap levels (faster, blurrier); negative ones sharper levels.
 * - VIRTUAL_TEXTURE_FILTERING: Quality (the game's), Balanced (trilinear
 *   becomes bilinear) or Performance (Balanced and no anisotropic filtering).
 * - VIRTUAL_ANISOTROPY: Default (the game's) or the level to use, 1 to 16.
 */
object TextureQuality {
    const val LOD_BIAS_KEY = "VIRTUAL_LOD_BIAS"
    const val FILTERING_KEY = "VIRTUAL_TEXTURE_FILTERING"
    const val ANISOTROPY_KEY = "VIRTUAL_ANISOTROPY"

    const val DEFAULT = "Default"
    const val PERFORMANCE = "Performance"
    const val BALANCED = "Balanced"
    const val QUALITY = "Quality"

    /** Slider stops, as stored. */
    val lodBiasOptions = listOf("-4", "-2", "-1", DEFAULT, "1", "2", "4")
    val filteringOptions = listOf(PERFORMANCE, BALANCED, QUALITY)
    val anisotropyOptions = listOf(DEFAULT, "1", "2", "4", "8", "16")

    /** Bias passed to NativeCore.setVirtualTextureSettings; 0 keeps the game's. */
    fun lodBias(value: String?): Float {
        val bias = value?.trim()?.toFloatOrNull() ?: return 0f
        return if (bias.isFinite()) bias.coerceIn(-4f, 4f) else 0f
    }

    /** 0 = quality, 1 = balanced, 2 = performance. */
    fun filtering(value: String?): Int = when (value?.trim()) {
        BALANCED -> 1
        PERFORMANCE -> 2
        else -> 0
    }

    /** 0 keeps the game's anisotropy; otherwise 1, 2, 4, 8 or 16. */
    fun anisotropy(value: String?): Int = value?.trim()?.toIntOrNull()?.takeIf { it in setOf(1, 2, 4, 8, 16) } ?: 0

    fun lodBiasIndex(value: String?): Int {
        val bias = lodBias(value)
        if (bias == 0f) return lodBiasOptions.indexOf(DEFAULT)
        return lodBiasOptions.indices.minBy { index ->
            val stop = lodBiasOptions[index].toFloatOrNull() ?: 0f
            kotlin.math.abs(stop - bias)
        }
    }

    fun anisotropyIndex(value: String?): Int = anisotropyOptions.indexOf(anisotropy(value).takeIf { it > 0 }?.toString() ?: DEFAULT)

    fun filteringOption(value: String?): String = when (filtering(value)) {
        1 -> BALANCED
        2 -> PERFORMANCE
        else -> QUALITY
    }
}
