package com.yassernull.rootgameturbo.core

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class FxaaTest {
    @Test
    fun enabledOnlyForTrue() {
        assertTrue(Fxaa.enabled("true"))
        assertTrue(Fxaa.enabled(" true "))
        assertFalse(Fxaa.enabled("false"))
        assertFalse(Fxaa.enabled(null))
        assertFalse(Fxaa.enabled("yes"))
    }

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
