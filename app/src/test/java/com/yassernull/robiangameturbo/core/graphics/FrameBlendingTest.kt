package com.yassernull.robiangameturbo.core.graphics

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class FrameBlendingTest {
    @Test
    fun offUnlessTrue() {
        assertFalse(FrameBlending.enabled(null))
        assertFalse(FrameBlending.enabled("false"))
        assertFalse(FrameBlending.enabled("yes"))
        assertTrue(FrameBlending.enabled("true"))
    }

    @Test
    fun shutterDefaultsAndClamps() {
        assertEquals(100, FrameBlending.shutter(null))
        assertEquals(100, FrameBlending.shutter("abc"))
        assertEquals(100, FrameBlending.shutter("NaN"))
        assertEquals(60, FrameBlending.shutter("60"))
        assertEquals(10, FrameBlending.shutter("0"))
        assertEquals(100, FrameBlending.shutter("250"))
    }
}
