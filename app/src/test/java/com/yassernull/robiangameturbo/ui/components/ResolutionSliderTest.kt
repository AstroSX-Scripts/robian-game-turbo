package com.yassernull.robiangameturbo.ui.components

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class ResolutionSliderTest {
    @Test
    fun defaultAndInvalidValuesMeanFullResolution() {
        assertNull(parseRenderScale("", 1080, 2400))
        assertNull(parseRenderScale("Default", 1080, 2400))
        assertNull(parseRenderScale("0x0", 1080, 2400))
    }

    @Test
    fun sliderValuesRoundTrip() {
        for (percent in 25..95 step 5) {
            val (width, height) = scaledResolution(1080, 2400, percent)
            val parsed = parseRenderScale("${width}x$height", 1080, 2400)!!
            assertEquals(percent, parsed.percent)
            assertFalse(parsed.custom)
        }
    }

    @Test
    fun oldPresetsAndOtherOrientationAreNotCustom() {
        val preset = parseRenderScale("723x1608", 1080, 2400)!!
        assertEquals(67, preset.percent)
        assertFalse(preset.custom)
        val landscape = parseRenderScale("1800x810", 1080, 2400)!!
        assertEquals(75, landscape.percent)
        assertFalse(landscape.custom)
    }

    @Test
    fun differentAspectRatioIsCustom() {
        assertTrue(parseRenderScale("720x1280", 1080, 2400)!!.custom)
    }

    @Test
    fun reducedResolution() {
        assertFalse(resolutionReduced("Default", 1080, 2400))
        assertFalse(resolutionReduced("1080x2400", 1080, 2400))
        assertTrue(resolutionReduced("810x1800", 1080, 2400))
        assertTrue(resolutionReduced("720x1280", 1080, 2400))
    }
}
