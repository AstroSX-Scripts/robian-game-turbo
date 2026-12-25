package com.yassernull.robiangameturbo.graphics

import org.junit.Assert.assertEquals
import org.junit.Test

class AntiAliasingTest {
    @Test
    fun modeIsReadFromItsKey() {
        assertEquals("FXAA", AntiAliasing.mode(mapOf("VIRTUAL_ANTI_ALIASING" to "FXAA")))
        assertEquals("SMAA", AntiAliasing.mode(mapOf("VIRTUAL_ANTI_ALIASING" to " SMAA ")))
        assertEquals("Off", AntiAliasing.mode(mapOf("VIRTUAL_ANTI_ALIASING" to "TXAA")))
        assertEquals("Off", AntiAliasing.mode(emptyMap()))
    }

    @Test
    fun theOldFxaaSwitchCountsOnlyWithoutTheModeKey() {
        assertEquals("FXAA", AntiAliasing.mode(mapOf("VIRTUAL_FXAA" to "true")))
        assertEquals("Off", AntiAliasing.mode(mapOf("VIRTUAL_FXAA" to "false")))
        assertEquals("SMAA", AntiAliasing.mode(mapOf("VIRTUAL_FXAA" to "true", "VIRTUAL_ANTI_ALIASING" to "SMAA")))
        assertEquals("Off", AntiAliasing.mode(mapOf("VIRTUAL_FXAA" to "true", "VIRTUAL_ANTI_ALIASING" to "Off")))
    }

    @Test
    fun smaaQualityDefaultsToHigh() {
        assertEquals("High", AntiAliasing.smaaQuality(null))
        assertEquals("High", AntiAliasing.smaaQuality("Extreme"))
        assertEquals("Ultra", AntiAliasing.smaaQuality("Ultra"))
        assertEquals("Low", AntiAliasing.smaaQuality(" Low"))
    }
}
