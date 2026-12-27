// Where the floating icon and the menu go
package com.yassernull.robiangameturbo.services.overlay

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class IconPlacesTest {
    private val icon = 144
    private val margin = 24

    // Width, height and the menu's side: a phone lying and standing, a small one, a tablet.
    private val screens = listOf(Triple(2376, 1080, 1008), Triple(1080, 2376, 1032), Triple(960, 540, 468), Triple(2560, 1600, 1080))

    @Test
    fun closedIconStaysAnywhere() = screens.forEach { (width, height, _) ->
        val places = IconPlaces(width, height, icon, margin)
        for (x in 0..width - icon step 37) assertEquals(x, places.x(x))
        for (y in 0..height - icon step 37) assertEquals(y, places.y(y))
        // Never so far out that it cannot be touched.
        assertEquals(-icon / 4, places.x(-9999))
        assertEquals(height - icon * 3 / 4, places.y(9999))
        for (y in listOf(0, height / 3, height - icon)) assertEquals(y.toFloat(), places.yAt(places.shareY(y)).toFloat(), 1f)
    }

    @Test
    fun openIconGoesToTheNearerOfTopAndBottom() = screens.forEach { (width, height, panel) ->
        val places = IconPlaces(width, height, icon, margin)
        for (x in -icon / 4..width - icon * 3 / 4 step 61) {
            for (y in -icon / 4..height - icon * 3 / 4 step 61) {
                val place = places.open(x, y, panel)
                assertEquals(if (y + icon / 2 <= height / 2) margin else height - icon - margin, place.iconY)
                assertTrue("$place", place.iconX in 0..width - icon)
                assertTrue("$place", place.panelX in 0..width - panel && place.panelY in 0..height - panel)
                // The menu stays still while the icon slides to its place.
                assertEquals(place, places.open(place.iconX, place.iconY, panel))
            }
        }
    }

    @Test
    fun menuDoesNotCoverTheIcon() = screens.forEach { (width, height, panel) ->
        val places = IconPlaces(width, height, icon, margin)
        for (x in 0..width - icon step 13) {
            for (y in listOf(0, height)) {
                val place = places.open(x, y, panel)
                val beside = place.panelX >= place.iconX + icon || place.panelX + panel <= place.iconX
                val above = place.panelY >= place.iconY + icon || place.panelY + panel <= place.iconY
                assertTrue("$place", beside || above)
            }
        }
    }
}
