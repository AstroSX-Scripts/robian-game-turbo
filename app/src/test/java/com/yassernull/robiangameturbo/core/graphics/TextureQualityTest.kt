package com.yassernull.robiangameturbo.core.graphics

import org.junit.Assert.assertEquals
import org.junit.Test

class TextureQualityTest {
    @Test
    fun lodBiasParsesAndClamps() {
        assertEquals(0f, TextureQuality.lodBias(null))
        assertEquals(0f, TextureQuality.lodBias(TextureQuality.DEFAULT))
        assertEquals(-2f, TextureQuality.lodBias("-2"))
        assertEquals(1.5f, TextureQuality.lodBias("1.5"))
        assertEquals(4f, TextureQuality.lodBias("9"))
        assertEquals(0f, TextureQuality.lodBias("NaN"))
    }

    @Test
    fun filteringMapsToNativeModes() {
        assertEquals(0, TextureQuality.filtering(null))
        assertEquals(0, TextureQuality.filtering(TextureQuality.QUALITY))
        assertEquals(1, TextureQuality.filtering(TextureQuality.BALANCED))
        assertEquals(2, TextureQuality.filtering(TextureQuality.PERFORMANCE))
        assertEquals(TextureQuality.QUALITY, TextureQuality.filteringOption("bogus"))
    }

    @Test
    fun anisotropyAcceptsPowersOfTwo() {
        assertEquals(0, TextureQuality.anisotropy(TextureQuality.DEFAULT))
        assertEquals(1, TextureQuality.anisotropy("1"))
        assertEquals(16, TextureQuality.anisotropy("16"))
        assertEquals(0, TextureQuality.anisotropy("3"))
        assertEquals(0, TextureQuality.anisotropyIndex("3"))
        assertEquals(4, TextureQuality.anisotropyIndex("8"))
    }

    @Test
    fun sliderIndexesFollowStoredValues() {
        assertEquals(3, TextureQuality.lodBiasIndex(null))
        assertEquals(0, TextureQuality.lodBiasIndex("-4"))
        assertEquals(5, TextureQuality.lodBiasIndex("2"))
        assertEquals(6, TextureQuality.lodBiasIndex("3.5"))
    }
}
