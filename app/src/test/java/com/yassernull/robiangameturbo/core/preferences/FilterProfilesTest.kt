package com.yassernull.robiangameturbo.core.preferences

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class FilterProfilesTest {
    @Test
    fun aGameStartsWithOneDefaultProfile() {
        val profiles = FilterProfiles.read(emptyMap())
        assertEquals(listOf(FilterProfile("")), profiles)
        assertEquals(0, FilterProfiles.active(emptyMap(), profiles.size))
        assertEquals("255", profiles[0].value("FILTER_RED"))
    }

    @Test
    fun profilesSurviveBeingSaved() {
        val profiles = listOf(
            FilterProfile(""),
            FilterProfile("Night, & = بروفايل").with(mapOf("FILTER_CONTRAST" to "20", "FILTER_HSL" to "1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18")),
        )
        val saved = FilterProfiles.changes(profiles, 1).mapNotNull { (key, value) -> value?.let { key to it } }.toMap()
        assertEquals(profiles, FilterProfiles.read(saved))
        assertEquals(1, FilterProfiles.active(saved, 2))
        // The engine reads the active profile's own settings.
        assertEquals("20", saved["FILTER_CONTRAST"])
        assertNull(FilterProfiles.changes(profiles, 0)["FILTER_CONTRAST"])
    }

    @Test
    fun defaultsAreNotKept() {
        val profile = FilterProfile("a").with(mapOf("FILTER_EXPOSURE" to "10")).with(mapOf("FILTER_EXPOSURE" to "0", "FILTER_TINT" to null))
        assertEquals(emptyMap<String, String>(), profile.values)
    }
}
