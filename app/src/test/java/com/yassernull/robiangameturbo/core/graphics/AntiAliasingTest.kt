package com.yassernull.robiangameturbo.core.graphics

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
    fun smaaQualityDefaultsToHigh() {
        assertEquals("High", AntiAliasing.smaaQuality(null))
        assertEquals("High", AntiAliasing.smaaQuality("Extreme"))
        assertEquals("Ultra", AntiAliasing.smaaQuality("Ultra"))
        assertEquals("Low", AntiAliasing.smaaQuality(" Low"))
    }
}
