package com.yassernull.robiangameturbo.core.graphics

import org.junit.Assert.assertEquals
import org.junit.Test

class UpscalerTest {
    @Test
    fun storedValuesMapToNativeModes() {
        assertEquals(0, Upscaler.mode(null))
        assertEquals(0, Upscaler.mode(""))
        assertEquals(0, Upscaler.mode(Upscaler.OFF))
        assertEquals(1, Upscaler.mode(Upscaler.SGSR))
        assertEquals(2, Upscaler.mode(Upscaler.SGSR_QUALITY))
        assertEquals(3, Upscaler.mode(Upscaler.NEAREST))
        assertEquals(0, Upscaler.mode("FSR"))
    }
}
