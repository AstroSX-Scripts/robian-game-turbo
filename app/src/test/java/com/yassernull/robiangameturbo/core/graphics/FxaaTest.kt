package com.yassernull.robiangameturbo.core.graphics

import org.junit.Assert.assertEquals
import org.junit.Test

class FxaaTest {
    @Test
    fun missingOrInvalidValuesUseTheDefaults() {
        assertEquals(75, Fxaa.strength(null))
        assertEquals(75, Fxaa.strength("abc"))
        assertEquals(75, Fxaa.strength("NaN"))
        assertEquals(50, Fxaa.precision(null))
        assertEquals(50, Fxaa.precision(""))
    }

    @Test
    fun valuesAreClampedToPercent() {
        assertEquals(0, Fxaa.strength("-5"))
        assertEquals(100, Fxaa.strength("250"))
        assertEquals(30, Fxaa.precision("30"))
        assertEquals(42, Fxaa.precision("42.7"))
    }
}
