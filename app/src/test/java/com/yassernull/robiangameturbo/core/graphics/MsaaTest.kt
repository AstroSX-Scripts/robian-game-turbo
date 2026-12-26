package com.yassernull.robiangameturbo.core.graphics

import org.junit.Assert.assertEquals
import org.junit.Test

class MsaaTest {
    @Test
    fun storedValuesMapToSampleLimits() {
        assertEquals(0, Msaa.samples(null))
        assertEquals(0, Msaa.samples(Msaa.DEFAULT))
        assertEquals(1, Msaa.samples("1x"))
        assertEquals(2, Msaa.samples("2x"))
        assertEquals(4, Msaa.samples("4x"))
        assertEquals(0, Msaa.samples("8x"))
        assertEquals(Msaa.DEFAULT, Msaa.option("bogus"))
        assertEquals("2x", Msaa.option("2x"))
    }
}
